#include "powercommscada/project/EncryptedPackageCapture.h"
#include "PackageSensitiveKeyPrivate.h"
#include "powercommscada/project/ProductionPackagePayloadValidator.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QTemporaryFile>
#include <QTemporaryDir>
#include <QtEndian>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <filesystem>
#include <map>

namespace powercommscada::project {
namespace {
constexpr qsizetype HeaderBytes = 20;
constexpr qsizetype TagBytes = 16;
constexpr qsizetype FrameHeaderBytes = 7;
constexpr qsizetype ChunkBytes = 65536;
const QByteArray Magic("PCSPKG2\n", 8);
using Cipher = std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)>;
bool fail(QString *error, const char *code) {
    if (error) *error = QString::fromLatin1(code);
    return false;
}
bool validLimits(const PackageCaptureLimits &l) {
    // GCM's per-invocation plaintext bound is 2^39-256 bits. Keep captures well below it.
    return l.maximumRecordBytes > 0 && l.maximumRecordBytes <= 192 * 1024 * 1024
        && l.package.maximumManifestBytes > 0 && l.package.maximumManifestBytes <= 1024 * 1024
        && l.package.maximumTotalBytes <= 10ULL * 1024 * 1024 * 1024
        && l.package.maximumTotalRecords <= 100000000 && l.package.maximumEntries <= 10000;
}
struct Digest {
    quint64 count = 0;
    quint64 bytes = 0;
    QCryptographicHash hash{QCryptographicHash::Sha256};
};
using Digests = std::map<QString, std::unique_ptr<Digest>>;
bool initialize(const PackageParticipantRegistry &registry, Digests *digests, QString *error) {
    QVector<PackageParticipantDescriptor> participants;
    if (!registry.resolveOrder(PackageCoverage::FullBackup, &participants, error)) return false;
    for (const auto &p : participants) digests->emplace(p.participantId, std::make_unique<Digest>());
    return !digests->empty() || fail(error, "CAPTURE_PARTICIPANTS_EMPTY");
}
bool add(Digests &digests, QStringView id, QByteArrayView payload,
         quint64 &totalRecords, quint64 &totalBytes, const PackageCaptureLimits &limits,
         QString *error) {
    const auto found = digests.find(id.toString());
    if (found == digests.end()) return fail(error, "CAPTURE_PARTICIPANT_UNKNOWN");
    if (payload.isEmpty() || static_cast<quint64>(payload.size()) > limits.maximumRecordBytes)
        return fail(error, "CAPTURE_RECORD_LIMIT");
    QJsonParseError jsonError;
    const auto json = QJsonDocument::fromJson(payload.toByteArray(), &jsonError);
    if (jsonError.error != QJsonParseError::NoError || !json.isObject())
        return fail(error, "CAPTURE_RECORD_JSON_INVALID");
    const auto bytes = static_cast<quint64>(payload.size()) + 1;
    auto &d = *found->second;
    if (totalRecords >= limits.package.maximumTotalRecords
        || bytes > limits.package.maximumTotalBytes - totalBytes
        || bytes > limits.package.maximumEntryBytes - d.bytes)
        return fail(error, "CAPTURE_TOTAL_LIMIT");
    ++d.count; d.bytes += bytes; ++totalRecords; totalBytes += bytes;
    d.hash.addData(payload); d.hash.addData(QByteArrayView("\n", 1));
    return true;
}
QVector<PackageEntry> digestEntries(const Digests &digests) {
    QVector<PackageEntry> entries;
    for (const auto &[id, ptr] : digests)
        entries.push_back({QStringLiteral("records/%1.ndjson").arg(id), id,
                           ptr->count, ptr->bytes, ptr->hash.result().toHex()});
    return entries;
}
bool match(const PackageManifest &manifest, const Digests &digests,
           const PackageParticipantRegistry &registry, QString *error) {
    QSet<QString> applicable;
    for (const auto &descriptor : registry.descriptors()) {
        if (digests.find(descriptor.participantId) == digests.end()) continue;
        if (descriptor.introducedSourceSchemaVersion > manifest.sourceSchemaVersion) {
            const auto &digest = *digests.at(descriptor.participantId);
            if (digest.count || digest.bytes) return fail(error, "CAPTURE_SOURCE_VERSION_PARTICIPANT");
        } else applicable.insert(descriptor.participantId);
    }
    if (manifest.entries.size() != applicable.size())
        return fail(error, "CAPTURE_ENTRY_COVERAGE_MISMATCH");
    QSet<QString> seen;
    for (const auto &entry : manifest.entries) {
        const auto found = digests.find(entry.participantId);
        if (found == digests.end() || !applicable.contains(entry.participantId)
            || seen.contains(entry.participantId))
            return fail(error, "CAPTURE_ENTRY_PARTICIPANT_MISMATCH");
        seen.insert(entry.participantId);
        const auto &d = *found->second;
        if (entry.recordCount != d.count || entry.uncompressedBytes != d.bytes
            || entry.sha256 != d.hash.result().toHex())
            return fail(error, "CAPTURE_ENTRY_DIGEST_MISMATCH");
    }
    return true;
}
bool initCipher(EVP_CIPHER_CTX *ctx, QByteArrayView key, const QByteArray &header, bool encrypt) {
    int written = 0;
    return key.size() == 32 && ctx
        && EVP_CipherInit_ex(ctx, EVP_aes_256_gcm(), nullptr, nullptr, nullptr, encrypt ? 1 : 0) == 1
        && EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, 12, nullptr) == 1
        && EVP_CipherInit_ex(ctx, nullptr, nullptr,
            reinterpret_cast<const unsigned char *>(key.data()),
            reinterpret_cast<const unsigned char *>(header.constData() + 8), encrypt ? 1 : 0) == 1
        && EVP_CipherUpdate(ctx, nullptr, &written,
            reinterpret_cast<const unsigned char *>(header.constData()), header.size()) == 1;
}
QByteArray frameHeader(quint8 type, quint16 idBytes, quint32 payloadBytes) {
    QByteArray header(FrameHeaderBytes, '\0');
    header[0] = static_cast<char>(type);
    qToBigEndian(idBytes, header.data() + 1);
    qToBigEndian(payloadBytes, header.data() + 3);
    return header;
}
} // namespace

class EncryptedPackageCaptureWriter::Impl {
public:
    QTemporaryFile file;
    QString destination;
    Cipher cipher{EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free};
    Digests digests;
    PackageParticipantRegistry registry;
    PackageCaptureLimits limits;
    quint64 records = 0, bytes = 0;
    bool failed = false, finished = false;
    bool write(QByteArrayView plain, QString *error) {
        QByteArray encrypted(ChunkBytes + EVP_MAX_BLOCK_LENGTH, Qt::Uninitialized);
        for (qsizetype offset = 0; offset < plain.size(); offset += ChunkBytes) {
            int length = 0;
            const auto amount = qMin(ChunkBytes, plain.size() - offset);
            if (EVP_EncryptUpdate(cipher.get(), reinterpret_cast<unsigned char *>(encrypted.data()),
                &length, reinterpret_cast<const unsigned char *>(plain.data() + offset),
                static_cast<int>(amount)) != 1 || file.write(encrypted.constData(), length) != length) {
                failed = true; return fail(error, "CAPTURE_ENCRYPT_WRITE_FAILED");
            }
        }
        return true;
    }
};
EncryptedPackageCaptureWriter::EncryptedPackageCaptureWriter(std::unique_ptr<Impl> impl)
    : m_impl(std::move(impl)) {}
EncryptedPackageCaptureWriter::~EncryptedPackageCaptureWriter() = default;

std::unique_ptr<EncryptedPackageCaptureWriter> EncryptedPackageCaptureWriter::open(
    QStringView path, QByteArrayView key, const PackageParticipantRegistry &registry,
    const PackageCaptureLimits &limits, QString *error) {
    if (key.size() != 32 || !validLimits(limits)) { fail(error, "CAPTURE_KEY_OR_LIMITS_INVALID"); return {}; }
    const QFileInfo target(path.toString());
    if (!target.isAbsolute() || QFileInfo::exists(target.filePath()) || target.isSymLink()
        || !target.dir().exists()) { fail(error, "CAPTURE_DESTINATION_INVALID"); return {}; }
    auto impl = std::make_unique<Impl>();
    impl->destination = target.absoluteFilePath(); impl->registry = registry; impl->limits = limits;
    if (!initialize(registry, &impl->digests, error)) return {};
    impl->file.setFileTemplate(target.dir().filePath(QStringLiteral(".pcspkg-XXXXXX")));
    if (!impl->file.open() || !impl->file.setPermissions(QFile::ReadOwner | QFile::WriteOwner)) {
        fail(error, "CAPTURE_STAGING_OPEN_FAILED"); return {};
    }
    QByteArray header = Magic + QByteArray(12, Qt::Uninitialized);
    if (RAND_bytes(reinterpret_cast<unsigned char *>(header.data() + 8), 12) != 1
        || !initCipher(impl->cipher.get(), key, header, true)
        || impl->file.write(header) != header.size()) {
        fail(error, "CAPTURE_ENCRYPT_INITIALIZATION_FAILED"); return {};
    }
    return std::unique_ptr<EncryptedPackageCaptureWriter>(new EncryptedPackageCaptureWriter(std::move(impl)));
}
bool EncryptedPackageCaptureWriter::append(QStringView participantId, QByteArrayView payload, QString *error) {
    auto &i = *m_impl;
    if (i.failed || i.finished) return fail(error, "CAPTURE_WRITER_CLOSED");
    if (!add(i.digests, participantId, payload, i.records, i.bytes, i.limits, error)) {
        i.failed = true; return false;
    }
    const auto id = participantId.toString().toUtf8();
    if (id.size() > 128) { i.failed = true; return fail(error, "CAPTURE_PARTICIPANT_ID_LIMIT"); }
    return i.write(frameHeader(1, id.size(), payload.size()), error)
        && i.write(id, error) && i.write(payload, error);
}
QVector<PackageEntry> EncryptedPackageCaptureWriter::entries() const { return digestEntries(m_impl->digests); }
bool EncryptedPackageCaptureWriter::finish(const PackageManifest &manifest, QString *error) {
    auto &i = *m_impl;
    if (i.failed || i.finished) return fail(error, "CAPTURE_WRITER_CLOSED");
    // Any failed finalization poisons this writer; recapture is required.
    i.failed = true;
    if (!manifest.security.encrypted || manifest.security.algorithm != QStringLiteral("AES-256-GCM")
        || !PackageManifestValidator::validate(manifest, i.registry, i.limits.package).isValid())
        return fail(error, "CAPTURE_MANIFEST_INVALID");
    if (!match(manifest, i.digests, i.registry, error)) return false;
    const auto payload = PackageManifestCodec::encode(manifest);
    if (static_cast<quint64>(payload.size()) > i.limits.package.maximumManifestBytes)
        return fail(error, "CAPTURE_MANIFEST_LIMIT");
    if (!i.write(frameHeader(2, 0, payload.size()), error) || !i.write(payload, error)) return false;
    unsigned char tail[EVP_MAX_BLOCK_LENGTH]; int length = 0;
    QByteArray tag(TagBytes, Qt::Uninitialized);
    if (EVP_EncryptFinal_ex(i.cipher.get(), tail, &length) != 1
        || i.file.write(reinterpret_cast<const char *>(tail), length) != length
        || EVP_CIPHER_CTX_ctrl(i.cipher.get(), EVP_CTRL_GCM_GET_TAG, TagBytes, tag.data()) != 1
        || i.file.write(tag) != tag.size() || !i.file.flush())
        return fail(error, "CAPTURE_ENCRYPT_FINALIZATION_FAILED");
    i.file.close();
    // Atomic create-if-absent: unlike rename/commit, this cannot replace a target.
    std::error_code code;
    std::filesystem::create_hard_link(std::filesystem::u8path(i.file.fileName().toUtf8().constData()),
        std::filesystem::u8path(i.destination.toUtf8().constData()), code);
    if (code) return fail(error, "CAPTURE_COMMIT_FAILED");
    i.finished = true; i.failed = false;
    return true;
}

namespace {
bool authenticateDevice(QIODevice &file, QByteArrayView key,
    const PackageCaptureControl &control, QString *error) {
    if (!file.seek(0) || !control.check(error)) return false;
    const auto header = file.read(HeaderBytes);
    Cipher cipher{EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free};
    if (header.size() != HeaderBytes || !header.startsWith(Magic)
        || !initCipher(cipher.get(), key, header, false)) return fail(error, "CAPTURE_HEADER_INVALID");
    qint64 remaining = file.size() - HeaderBytes - TagBytes;
    if (remaining < FrameHeaderBytes) return fail(error, "CAPTURE_FILE_LIMIT");
    QByteArray plain(ChunkBytes + EVP_MAX_BLOCK_LENGTH, Qt::Uninitialized);
    while (remaining > 0) {
        if (!control.check(error)) return false;
        const auto encrypted = file.read(qMin<qint64>(remaining, ChunkBytes));
        if (encrypted.isEmpty()) return fail(error, "CAPTURE_READ_FAILED");
        remaining -= encrypted.size(); int length = 0;
        if (EVP_DecryptUpdate(cipher.get(), reinterpret_cast<unsigned char *>(plain.data()), &length,
            reinterpret_cast<const unsigned char *>(encrypted.constData()), encrypted.size()) != 1)
            return fail(error, "CAPTURE_DECRYPT_FAILED");
        // First pass does not parse plaintext or call any record callback.
        OPENSSL_cleanse(plain.data(), plain.size());
    }
    auto tag = file.read(TagBytes); int length = 0;
    if (tag.size() != TagBytes || !file.atEnd()
        || EVP_CIPHER_CTX_ctrl(cipher.get(), EVP_CTRL_GCM_SET_TAG, TagBytes, tag.data()) != 1
        || EVP_DecryptFinal_ex(cipher.get(), reinterpret_cast<unsigned char *>(plain.data()), &length) != 1)
        return fail(error, "CAPTURE_AUTHENTICATION_FAILED");
    OPENSSL_cleanse(plain.data(), plain.size());
    return control.check(error);
}
bool verifyDevice(QIODevice &file, QByteArrayView key,
    const PackageParticipantRegistry &registry, PackageManifest *manifest,
    const PackageCaptureLimits &limits, const PackageCaptureControl *control,
    const AuthenticatedPackageRecordVisitor &visitor, QString *error) {
    if (!manifest || key.size() != 32 || !validLimits(limits)) return fail(error, "CAPTURE_KEY_OR_LIMITS_INVALID");
    *manifest = {};
    if (!file.isOpen() || file.isSequential() || !file.seek(0))
        return fail(error, "CAPTURE_OPEN_FAILED");
    if (control && !control->check(error)) return false;
    const quint64 maxFile = limits.package.maximumTotalBytes
        + limits.package.maximumTotalRecords * (FrameHeaderBytes + 128ULL)
        + limits.package.maximumManifestBytes + HeaderBytes + TagBytes + FrameHeaderBytes;
    if (file.size() < HeaderBytes + TagBytes + FrameHeaderBytes
        || static_cast<quint64>(file.size()) > maxFile) return fail(error, "CAPTURE_FILE_LIMIT");
    const auto header = file.read(HeaderBytes);
    Cipher cipher{EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free};
    if (!header.startsWith(Magic) || !initCipher(cipher.get(), key, header, false))
        return fail(error, "CAPTURE_HEADER_INVALID");
    Digests digests;
    if (!initialize(registry, &digests, error)) return false;
    quint64 records = 0, bytes = 0;
    PackageManifest candidate;
    bool ended = false;
    QByteArray buffer;
    auto consume = [&]() -> bool {
        while (buffer.size() >= FrameHeaderBytes) {
            if (ended) return fail(error, "CAPTURE_AFTER_MANIFEST");
            const auto type = static_cast<quint8>(buffer[0]);
            const auto idLength = qFromBigEndian<quint16>(buffer.constData() + 1);
            const auto payloadLength = qFromBigEndian<quint32>(buffer.constData() + 3);
            if ((type != 1 && type != 2) || idLength > 128 || !payloadLength
                || (type == 1 && (!idLength || payloadLength > limits.maximumRecordBytes))
                || (type == 2 && (idLength || payloadLength > limits.package.maximumManifestBytes)))
                return fail(error, "CAPTURE_FRAME_LIMIT");
            const qsizetype frameBytes = FrameHeaderBytes + idLength + payloadLength;
            if (buffer.size() < frameBytes) break;
            const QByteArrayView payload(buffer.constData() + FrameHeaderBytes + idLength, payloadLength);
            if (control && !control->check(error)) return false;
            if (type == 1) {
                const auto id = QString::fromUtf8(buffer.constData() + FrameHeaderBytes, idLength);
                if (!add(digests, id, payload, records, bytes, limits, error)) return false;
                if (visitor) {
                    if (!validateProductionPackagePayload(id, payload))
                        return fail(error, "CAPTURE_RECORD_TYPE_INVALID");
                    try { if (!visitor(id, payload, error)) return false; }
                    catch (...) { return fail(error, "CAPTURE_VISITOR_FAILED"); }
                    if (control && !control->check(error)) return false;
                }
            } else {
                if (!PackageManifestCodec::decode(payload, limits.package, &candidate, nullptr))
                    return fail(error, "CAPTURE_MANIFEST_DECODE_INVALID");
                ended = true;
            }
            buffer.remove(0, frameBytes);
        }
        return true;
    };
    qint64 remaining = file.size() - HeaderBytes - TagBytes;
    QByteArray plain(ChunkBytes + EVP_MAX_BLOCK_LENGTH, Qt::Uninitialized);
    while (remaining > 0) {
        if (control && !control->check(error)) return false;
        const auto encrypted = file.read(qMin<qint64>(remaining, ChunkBytes));
        if (encrypted.isEmpty()) return fail(error, "CAPTURE_READ_FAILED");
        remaining -= encrypted.size(); int length = 0;
        if (EVP_DecryptUpdate(cipher.get(), reinterpret_cast<unsigned char *>(plain.data()), &length,
            reinterpret_cast<const unsigned char *>(encrypted.constData()), encrypted.size()) != 1)
            return fail(error, "CAPTURE_DECRYPT_FAILED");
        buffer.append(plain.constData(), length);
        if (!consume()) return false;
    }
    auto tag = file.read(TagBytes); int length = 0;
    if (tag.size() != TagBytes || !file.atEnd()
        || EVP_CIPHER_CTX_ctrl(cipher.get(), EVP_CTRL_GCM_SET_TAG, TagBytes, tag.data()) != 1
        || EVP_DecryptFinal_ex(cipher.get(), reinterpret_cast<unsigned char *>(plain.data()), &length) != 1)
        return fail(error, "CAPTURE_AUTHENTICATION_FAILED");
    buffer.append(plain.constData(), length);
    if (!consume() || !ended || !buffer.isEmpty()) return fail(error, "CAPTURE_INCOMPLETE");
    if (!candidate.security.encrypted || candidate.security.algorithm != QStringLiteral("AES-256-GCM")
        || !PackageManifestValidator::validate(candidate, registry, limits.package).isValid())
        return fail(error, "CAPTURE_MANIFEST_INVALID");
    if (!match(candidate, digests, registry, error)) return false;
    if (control && !control->check(error)) return false;
    *manifest = std::move(candidate);
    return true;
}
} // namespace

bool PackageCaptureControl::check(QString *error) const {
    try {
        if (isCancelled && isCancelled()) return fail(error, "CAPTURE_CANCELLED");
        if (deadline.hasExpired()) return fail(error, "CAPTURE_TIMEOUT");
        if (!authorize) return fail(error, "CAPTURE_AUTHORIZATION_REQUIRED");
        if (!authorize(error)) return fail(error, "CAPTURE_AUTHORIZATION_REVOKED");
        if (isCancelled && isCancelled()) return fail(error, "CAPTURE_CANCELLED");
        if (deadline.hasExpired()) return fail(error, "CAPTURE_TIMEOUT");
        return true;
    } catch (...) { return fail(error, "CAPTURE_AUTHORIZATION_FAILED"); }
}

bool EncryptedPackageCaptureVerifier::verify(QStringView path, QByteArrayView key,
    const PackageParticipantRegistry &registry, PackageManifest *manifest,
    const PackageCaptureLimits &limits, QString *error) {
    const FrozenPackageKey frozenKey(key);
    const auto frozenPath = path.toString();
    if (manifest) *manifest = {};
    if (!manifest || !frozenKey.valid() || !validLimits(limits))
        return fail(error, "CAPTURE_KEY_OR_LIMITS_INVALID");
    QFile file(frozenPath);
    if (!file.open(QIODevice::ReadOnly)) return fail(error, "CAPTURE_OPEN_FAILED");
    const quint64 maximum = limits.package.maximumTotalBytes
        + limits.package.maximumTotalRecords * (FrameHeaderBytes + 128ULL)
        + limits.package.maximumManifestBytes + HeaderBytes + TagBytes + FrameHeaderBytes;
    if (file.size() < HeaderBytes + TagBytes + FrameHeaderBytes
        || static_cast<quint64>(file.size()) > maximum) return fail(error, "CAPTURE_FILE_LIMIT");
    PackageCaptureControl localRead;
    localRead.authorize = [](QString *) { return true; }; // Local verification only; no restore authority.
    if (!authenticateDevice(file, frozenKey.view(), localRead, error)) return false;
    return verifyDevice(file, frozenKey.view(), registry, manifest, limits, &localRead, {}, error);
}

bool EncryptedPackageCaptureVerifier::visitAuthenticated(QIODevice &source, QByteArrayView key,
    const PackageParticipantRegistry &registry, const AuthenticatedPackageRecordVisitor &visitor,
    PackageManifest *manifest, const PackageCaptureControl &control,
    const PackageCaptureLimits &limits, QString *error) {
    const FrozenPackageKey frozenKey(key);
    if (manifest) *manifest = {};
    if (!manifest || !visitor || !frozenKey.valid() || !validLimits(limits))
        return fail(error, "CAPTURE_KEY_OR_LIMITS_INVALID");
    if (!control.check(error)) return false;
    if (!source.isOpen() || !source.isReadable()
        || (!source.isSequential() && !source.seek(0)))
        return fail(error, "CAPTURE_OPEN_FAILED");
    QTemporaryDir directory(QDir::temp().filePath(QStringLiteral("pcspkg-private-XXXXXX")));
    if (!directory.isValid()
        || !QFile::setPermissions(directory.path(), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner))
        return fail(error, "CAPTURE_STAGING_OPEN_FAILED");
    QTemporaryFile snapshot(QDir(directory.path()).filePath(QStringLiteral("cipher-XXXXXX")));
    if (!snapshot.open() || !snapshot.setPermissions(QFile::ReadOwner | QFile::WriteOwner))
        return fail(error, "CAPTURE_STAGING_OPEN_FAILED");
    const quint64 maximum = limits.package.maximumTotalBytes
        + limits.package.maximumTotalRecords * (FrameHeaderBytes + 128ULL)
        + limits.package.maximumManifestBytes + HeaderBytes + TagBytes + FrameHeaderBytes;
    quint64 copied = 0;
    QCryptographicHash sourceHash(QCryptographicHash::Sha256);
    while (!source.atEnd()) {
        if (!control.check(error)) return false;
        const auto block = source.read(ChunkBytes);
        if (block.isEmpty()) return fail(error, "CAPTURE_READ_FAILED");
        if (static_cast<quint64>(block.size()) > maximum - copied)
            return fail(error, "CAPTURE_FILE_LIMIT");
        if (snapshot.write(block) != block.size()) return fail(error, "CAPTURE_STAGING_WRITE_FAILED");
        sourceHash.addData(block);
        copied += block.size();
    }
    if (!snapshot.flush()) return fail(error, "CAPTURE_STAGING_WRITE_FAILED");
    if (!control.expectedEncryptedSha256.isEmpty()
        && sourceHash.result().toHex() != control.expectedEncryptedSha256)
        return fail(error, "CAPTURE_ARTIFACT_DIGEST_MISMATCH");
    // Reopen the private copy read-only. Linux unlinks its name while holding
    // the descriptor, so even a later source replacement cannot affect it.
    QFile immutable(snapshot.fileName());
    if (!immutable.open(QIODevice::ReadOnly)) return fail(error, "CAPTURE_OPEN_FAILED");
    snapshot.close();
#ifdef Q_OS_UNIX
    if (!QFile::remove(immutable.fileName())) return fail(error, "CAPTURE_STAGING_CLEANUP_FAILED");
#endif
    if (!authenticateDevice(immutable, frozenKey.view(), control, error)) return false;
    PackageManifest authenticated;
    if (!verifyDevice(immutable, frozenKey.view(), registry, &authenticated, limits, &control, {}, error))
        return false;
    try {
        if (control.validateAuthenticatedManifest
            && !control.validateAuthenticatedManifest(authenticated, error)) return false;
    } catch (...) { return fail(error, "CAPTURE_MANIFEST_POLICY_FAILED"); }
    PackageManifest replayed;
    if (!verifyDevice(immutable, frozenKey.view(), registry, &replayed, limits, &control, visitor, error))
        return false;
    if (PackageManifestCodec::encode(authenticated) != PackageManifestCodec::encode(replayed))
        return fail(error, "CAPTURE_SNAPSHOT_CHANGED");
    *manifest = std::move(authenticated);
    return true;
}
} // namespace powercommscada::project
