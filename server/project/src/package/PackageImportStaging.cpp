#include "powercommscada/project/PackageImportStaging.h"
#include "PackageSensitiveKeyPrivate.h"
#include "powercommscada/project/IdentityPackageCodec.h"
#include "powercommscada/project/PackageRecoveryIsolation.h"
#include "powercommscada/project/PackageRecoverySourceCatalog.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QUuid>
#include <cerrno>
#include <limits>
#ifdef Q_OS_UNIX
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#endif

namespace powercommscada::project {
using namespace Qt::StringLiterals;
namespace {
constexpr qint64 Chunk = 65536;
bool fail(QString *error, const char *code) {
    if (error) *error = QString::fromLatin1(code);
    return false;
}
bool opaqueId(QStringView id) {
    static const QRegularExpression expression(QStringLiteral("\\A[a-f0-9]{32}\\z"));
    return expression.match(id.toString()).hasMatch();
}
bool actorId(QStringView id) {
    static const QRegularExpression expression(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._:-]{0,63}\\z"));
    return expression.match(id.toString()).hasMatch();
}
bool sha256(QByteArrayView digest) {
    static const QRegularExpression expression(QStringLiteral("\\A[a-f0-9]{64}\\z"));
    return expression.match(QString::fromLatin1(digest.data(), digest.size())).hasMatch();
}
QByteArray digestJson(const QJsonObject &json) {
    return QCryptographicHash::hash(QJsonDocument(json).toJson(QJsonDocument::Compact),
                                    QCryptographicHash::Sha256).toHex();
}
} // namespace

class PackageImportStaging::Impl {
public:
    QString root;
    PackageParticipantRegistry registry;
    PackageImportStagingLimits limits;
    mutable QMutex mutex;
#ifdef Q_OS_UNIX
    int rootFd = -1;
    ~Impl() { if (rootFd >= 0) ::close(rootFd); }
    static bool protectedDirectory(int fd, bool final) {
        struct stat st{};
        if (::fstat(fd, &st) || !S_ISDIR(st.st_mode)
            || (st.st_uid != ::geteuid() && st.st_uid != 0)) return false;
        if (final) return st.st_uid == ::geteuid() && (st.st_mode & 0777) == 0700;
        // A root-owned sticky ancestor such as /tmp protects an owned 0700
        // child from another uid's rename; all other writable ancestors fail.
        return !(st.st_mode & 0022) || (st.st_uid == 0 && (st.st_mode & S_ISVTX));
    }
    bool establish(QString *error) {
        int current = ::open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        if (current < 0) return fail(error, "STAGING_DIRECTORY_INVALID");
        const auto parts = root.split(u'/', Qt::SkipEmptyParts);
        for (qsizetype index = 0; index < parts.size(); ++index) {
            if (!protectedDirectory(current, false)) { ::close(current); return fail(error, "STAGING_DIRECTORY_INVALID"); }
            const auto name = parts[index].toUtf8();
            int next = ::openat(current, name.constData(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
            if (next < 0 && index == parts.size() - 1) {
                if (::mkdirat(current, name.constData(), 0700)) { ::close(current); return fail(error, "STAGING_DIRECTORY_INVALID"); }
                next = ::openat(current, name.constData(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
            }
            ::close(current); current = next;
            if (current < 0) return fail(error, "STAGING_DIRECTORY_INVALID");
        }
        if (parts.isEmpty() || !protectedDirectory(current, true)) {
            ::close(current); return fail(error, "STAGING_DIRECTORY_INVALID");
        }
        rootFd = current; return true;
    }
    bool openFile(QStringView name, QFile *file, quint64 maximum, QString *error) const {
        const auto utf8 = name.toString().toUtf8();
        const int fd = ::openat(rootFd, utf8.constData(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
        if (fd < 0) return fail(error, "STAGING_ARTIFACT_NOT_OWNED");
        struct stat st{};
        if (::fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_uid != ::geteuid()
            || st.st_nlink != 1 || (st.st_mode & 0777) != 0600 || st.st_size < 0
            || static_cast<quint64>(st.st_size) > maximum) {
            ::close(fd); return fail(error, "STAGING_ARTIFACT_NOT_OWNED");
        }
        if (!file->open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) {
            ::close(fd); return fail(error, "STAGING_ARTIFACT_NOT_OWNED");
        }
        return true;
    }
    bool createFile(QStringView name, QFile *file, QString *error) const {
        const auto utf8 = name.toString().toUtf8();
        const int fd = ::openat(rootFd, utf8.constData(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (fd < 0) return fail(error, "STAGING_WRITE_FAILED");
        if (!file->open(fd, QIODevice::WriteOnly, QFileDevice::AutoCloseHandle)) {
            ::close(fd); return fail(error, "STAGING_WRITE_FAILED");
        }
        return true;
    }
    bool unlink(QStringView name) const {
        const auto utf8 = name.toString().toUtf8();
        return ::unlinkat(rootFd, utf8.constData(), 0) == 0;
    }
    bool link(QStringView from, QStringView to) const {
        const auto source = from.toString().toUtf8(), target = to.toString().toUtf8();
        return ::linkat(rootFd, source.constData(), rootFd, target.constData(), 0) == 0;
    }
    bool sync(const QFile &file) const { return ::fsync(file.handle()) == 0; }
    bool syncDirectory() const { return ::fsync(rootFd) == 0; }
    bool names(QStringList *out, QString *error) const {
        // openat('.') gives a new directory position; dup would share offsets.
        const int fd = ::openat(rootFd, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        DIR *directory = fd < 0 ? nullptr : ::fdopendir(fd);
        if (!directory) { if (fd >= 0) ::close(fd); return fail(error, "STAGING_DIRECTORY_INVALID"); }
        bool ok = true;
        errno = 0;
        while (const auto *entry = ::readdir(directory)) {
            const QString name = QString::fromUtf8(entry->d_name);
            if (name == u"." || name == u"..") continue;
            if (out->size() >= 3 * limits.maximumArtifacts + 16) { ok = false; break; }
            out->append(name);
        }
        if (errno) ok = false;
        ::closedir(directory);
        return ok || fail(error, "STAGING_STORAGE_LIMIT");
    }
#else
    bool establish(QString *e) { return fail(e, "STAGING_PLATFORM_UNSUPPORTED"); }
    bool openFile(QStringView, QFile *, quint64, QString *e) const { return fail(e, "STAGING_PLATFORM_UNSUPPORTED"); }
    bool createFile(QStringView, QFile *, QString *e) const { return fail(e, "STAGING_PLATFORM_UNSUPPORTED"); }
    bool unlink(QStringView) const { return false; }
    bool link(QStringView, QStringView) const { return false; }
    bool sync(const QFile &) const { return false; }
    bool syncDirectory() const { return false; }
    bool names(QStringList *, QString *e) const { return fail(e, "STAGING_PLATFORM_UNSUPPORTED"); }
#endif
    QString cipher(QStringView id) const { return id.toString() + u".cipher"; }
    QString metadata(QStringView id) const { return id.toString() + u".json"; }
    bool readMetadata(const OwnedPackageArtifactRef &ref, quint64 *bytes, QString *error,
                      bool inspectCipher = true) const {
        if (!opaqueId(ref.artifactId) || !actorId(ref.ownerActorId) || !sha256(ref.encryptedSha256))
            return fail(error, "STAGING_ARTIFACT_REFERENCE_INVALID");
        QFile meta, encrypted;
        if (!openFile(metadata(ref.artifactId), &meta, 1024, error)
            || (inspectCipher && !openFile(cipher(ref.artifactId), &encrypted, limits.maximumArtifactBytes, error))) return false;
        const auto metadataBytes = meta.read(1025);
        if (metadataBytes.size() > 1024 || !meta.atEnd()) return fail(error, "STAGING_METADATA_INVALID");
        QJsonParseError parse;
        const auto document = QJsonDocument::fromJson(metadataBytes, &parse);
        if (parse.error != QJsonParseError::NoError || !document.isObject())
            return fail(error, "STAGING_METADATA_INVALID");
        const auto object = document.object();
        bool sizeOk = false;
        const auto length = object.value(u"bytes"_s).toString().toULongLong(&sizeOk);
        if (object.size() != 5 || object.value(u"schemaVersion"_s).toInt() != 1
            || object.value(u"artifactId"_s).toString() != ref.artifactId
            || object.value(u"ownerActorId"_s).toString() != ref.ownerActorId
            || object.value(u"encryptedSha256"_s).toString().toLatin1() != ref.encryptedSha256
            || !sizeOk || length < 43 || length > limits.maximumArtifactBytes
            || (inspectCipher && static_cast<quint64>(encrypted.size()) != length))
            return fail(error, "STAGING_ARTIFACT_NOT_OWNED");
        if (bytes) *bytes = length;
        return true;
    }
    bool verify(const OwnedPackageArtifactRef &ref, const PackageCaptureControl &control,
                QString *error) const {
        if (!control.check(error) || !readMetadata(ref, nullptr, error)) return false;
        QFile source;
        if (!openFile(cipher(ref.artifactId), &source, limits.maximumArtifactBytes, error)) return false;
        QCryptographicHash hash(QCryptographicHash::Sha256);
        quint64 bytes = 0;
        while (!source.atEnd()) {
            if (!control.check(error)) return false;
            const auto block = source.read(Chunk);
            if (block.isEmpty()) return fail(error, "STAGING_READ_FAILED");
            if (static_cast<quint64>(block.size()) > limits.maximumArtifactBytes - bytes)
                return fail(error, "STAGING_STORAGE_LIMIT");
            bytes += block.size();
            hash.addData(block);
        }
        if (!control.check(error)) return false;
        return hash.result().toHex() == ref.encryptedSha256
            || fail(error, "STAGING_ARTIFACT_DIGEST_MISMATCH");
    }
};

PackageImportStaging::PackageImportStaging(std::unique_ptr<Impl> impl) : m_impl(std::move(impl)) {}
PackageImportStaging::~PackageImportStaging() = default;

std::unique_ptr<PackageImportStaging> PackageImportStaging::open(QStringView path,
    const PackageParticipantRegistry &registry, const PackageImportStagingLimits &limits,
    QString *error) {
    const QFileInfo directory(path.toString());
    if (!directory.isAbsolute() || directory.isSymLink()
        || limits.maximumArtifactBytes < 43 || limits.maximumArtifactBytes > 24ULL * 1024 * 1024 * 1024
        || limits.maximumStoredBytes < limits.maximumArtifactBytes
        || limits.maximumStoredBytes > 100ULL * 1024 * 1024 * 1024
        || !limits.maximumArtifacts || limits.maximumArtifacts > 10000
        || limits.maximumDurationMs <= 0 || limits.maximumDurationMs > 300000
        || limits.acceptedSourceSchemaVersions.isEmpty()) {
        fail(error, "STAGING_CONFIGURATION_INVALID"); return {};
    }
    QVector<PackageParticipantDescriptor> ordered;
    if (!registry.resolveOrder(PackageCoverage::FullBackup, &ordered, error) || ordered.isEmpty()) return {};
    auto impl = std::make_unique<Impl>();
    impl->root = directory.absoluteFilePath(); impl->registry = registry; impl->limits = limits;
    if (!impl->establish(error)) return {};
    return std::unique_ptr<PackageImportStaging>(new PackageImportStaging(std::move(impl)));
}

bool PackageImportStaging::upload(QStringView actor, QIODevice &upload,
    const PackageCaptureControl &control, OwnedPackageArtifactRef *out, QString *error) {
    const auto frozenActor = actor.size() <= 64 && actorId(actor) ? actor.toString() : QString{};
    if (out) *out = {};
    if (!out || frozenActor.isEmpty() || !upload.isOpen() || !upload.isReadable())
        return fail(error, "STAGING_UPLOAD_INVALID");
    QMutexLocker locker(&m_impl->mutex);
    auto checked = control;
    if (checked.deadline.isForever() || checked.deadline.remainingTime() > m_impl->limits.maximumDurationMs)
        checked.deadline = QDeadlineTimer(m_impl->limits.maximumDurationMs);
    if (!checked.check(error)) return false;
    quint64 used = 0; quint32 count = 0;
    QStringList files;
    if (!m_impl->names(&files, error)) return false;
    for (const auto &name : files) {
        const auto id = name.section(u'.', 0, 0);
        if (name.startsWith(u".upload-")) return fail(error, "STAGING_ORPHAN_CLEANUP_REQUIRED");
        if (!opaqueId(id) || !(name.endsWith(u".cipher") || name.endsWith(u".json")))
            return fail(error, "STAGING_DIRECTORY_INVALID");
        if (!name.endsWith(u".cipher")) {
            QFile metadata;
            if (!m_impl->openFile(name, &metadata, 1024, error)) return false;
            continue;
        }
        QFile cipher;
        if (!m_impl->openFile(name, &cipher, m_impl->limits.maximumArtifactBytes, error)) return false;
        if (static_cast<quint64>(cipher.size()) > m_impl->limits.maximumStoredBytes - used)
            return fail(error, "STAGING_STORAGE_LIMIT");
        used += cipher.size(); ++count;
    }
    if (count >= m_impl->limits.maximumArtifacts) return fail(error, "STAGING_STORAGE_LIMIT");
    const QString pendingName = QStringLiteral(".upload-") + QUuid::createUuid().toString(QUuid::Id128);
    QFile pending;
    if (!m_impl->createFile(pendingName, &pending, error)) return false;
    struct PendingCleanup {
        const Impl &impl;
        QString name;
        ~PendingCleanup() { (void)impl.unlink(name); }
    } cleanup{*m_impl, pendingName};
    quint64 bytes = 0;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    while (!upload.atEnd()) {
        if (!checked.check(error)) return false;
        const auto block = upload.read(Chunk);
        if (block.isEmpty()) return fail(error, "STAGING_READ_FAILED");
        const auto length = static_cast<quint64>(block.size());
        if (length > m_impl->limits.maximumArtifactBytes - bytes
            || length > m_impl->limits.maximumStoredBytes - used - bytes)
            return fail(error, "STAGING_STORAGE_LIMIT");
        if (pending.write(block) != block.size()) return fail(error, "STAGING_WRITE_FAILED");
        hash.addData(block); bytes += length;
    }
    if (!checked.check(error)) return false;
    if (bytes < 43 || !pending.flush() || !m_impl->sync(pending))
        return fail(error, "STAGING_UPLOAD_INCOMPLETE");
    OwnedPackageArtifactRef ref{QUuid::createUuid().toString(QUuid::Id128), frozenActor, hash.result().toHex()};
    pending.close();
    if (!m_impl->link(pendingName, m_impl->cipher(ref.artifactId))) return fail(error, "STAGING_WRITE_FAILED");
    (void)m_impl->unlink(pendingName);
    const QString metadataPendingName = QStringLiteral(".upload-") + QUuid::createUuid().toString(QUuid::Id128);
    QFile metadata;
    PendingCleanup metadataCleanup{*m_impl, metadataPendingName};
    const auto json = QJsonDocument(QJsonObject{
        {u"schemaVersion"_s, 1}, {u"artifactId"_s, ref.artifactId},
        {u"ownerActorId"_s, ref.ownerActorId}, {u"encryptedSha256"_s, QString::fromLatin1(ref.encryptedSha256)},
        {u"bytes"_s, QString::number(bytes)}}).toJson(QJsonDocument::Compact);
    if (!m_impl->createFile(metadataPendingName, &metadata, error)
        || metadata.write(json) != json.size() || !metadata.flush() || !m_impl->sync(metadata)) {
        (void)m_impl->unlink(m_impl->cipher(ref.artifactId));
        return fail(error, "STAGING_WRITE_FAILED");
    }
    if (!checked.check(error)) { (void)m_impl->unlink(m_impl->cipher(ref.artifactId)); return false; }
    metadata.close();
    if (!m_impl->link(metadataPendingName, m_impl->metadata(ref.artifactId))) {
        (void)m_impl->unlink(m_impl->cipher(ref.artifactId)); return fail(error, "STAGING_WRITE_FAILED");
    }
    (void)m_impl->unlink(metadataPendingName);
    if (!m_impl->syncDirectory()) {
        (void)m_impl->unlink(m_impl->cipher(ref.artifactId)); (void)m_impl->unlink(m_impl->metadata(ref.artifactId));
        return fail(error, "STAGING_WRITE_FAILED");
    }
    if (!checked.check(error)) {
        (void)m_impl->unlink(m_impl->cipher(ref.artifactId)); (void)m_impl->unlink(m_impl->metadata(ref.artifactId));
        return false;
    }
    *out = std::move(ref);
    return true;
}

bool PackageImportStaging::verifyOwnership(const OwnedPackageArtifactRef &ref,
    const PackageCaptureControl &control, QString *error) const {
    QMutexLocker locker(&m_impl->mutex);
    auto checked = control;
    if (checked.deadline.isForever() || checked.deadline.remainingTime() > m_impl->limits.maximumDurationMs)
        checked.deadline = QDeadlineTimer(m_impl->limits.maximumDurationMs);
    return m_impl->verify(ref, checked, error);
}

bool PackageImportStaging::preflight(const OwnedPackageArtifactRef &reference, QByteArrayView key,
    const PackageCaptureControl &control, PackageImportPreflightReport *out, QString *error) const {
    const FrozenPackageKey frozenKey(key);
    const auto ref = reference;
    if (out) *out = {};
    if (!out) return fail(error, "STAGING_REPORT_REQUIRED");
    if (!frozenKey.valid()) return fail(error, "CAPTURE_KEY_OR_LIMITS_INVALID");
    QMutexLocker locker(&m_impl->mutex);
    auto checked = control;
    if (checked.deadline.isForever() || checked.deadline.remainingTime() > m_impl->limits.maximumDurationMs)
        checked.deadline = QDeadlineTimer(m_impl->limits.maximumDurationMs);
    if (!m_impl->verify(ref, checked, error)) return false;
    QFile source;
    if (!m_impl->openFile(m_impl->cipher(ref.artifactId), &source, m_impl->limits.maximumArtifactBytes, error)) return false;
    checked.expectedEncryptedSha256 = ref.encryptedSha256;
    QSet<QString> declaredSecretRefs;
    const auto previous = checked.validateAuthenticatedManifest;
    checked.validateAuthenticatedManifest = [&](const PackageManifest &manifest, QString *why) {
        if (manifest.formatVersion != PackageManifest::CurrentFormatVersion
            || manifest.scope != PackageScope::Instance || manifest.packageType != PackageCoverage::FullBackup)
            return fail(why, "STAGING_INSTANCE_BACKUP_REQUIRED");
        if (!m_impl->limits.acceptedSourceSchemaVersions.contains(manifest.sourceSchemaVersion))
            return fail(why, "STAGING_SOURCE_SCHEMA_UNSUPPORTED");
        if (!manifest.unmetDependencies.isEmpty()) return fail(why, "STAGING_REFERENCE_INCOMPLETE");
        for (const auto &reference : manifest.externalSecretRefs) declaredSecretRefs.insert(reference);
        return !previous || previous(manifest, why);
    };
    quint64 records = 0;
    QSet<QString> requiredSecretRefs;
    QCryptographicHash typedDigest(QCryptographicHash::Sha256);
    PackageManifest manifest;
    const auto visitor = [&](QStringView id, QByteArrayView payload, QString *why) {
        if (id == u"identity.accounts") {
            IdentityPackageRecord account;
            if (!IdentityPackageCodec::decode(payload, IdentityPackageImportMode::SameIdentityDomainRestore,
                ReferenceRewriteMap{}, &account)) return fail(why, "CAPTURE_RECORD_TYPE_INVALID");
            if (account.password) {
                if (!declaredSecretRefs.contains(account.password->pepperRef))
                    return fail(why, "STAGING_SECRET_REFERENCE_UNDECLARED");
                // Bounded by the authenticated manifest's maximumEntries,
                // never by maximumTotalRecords or uploaded account count.
                requiredSecretRefs.insert(account.password->pepperRef);
            }
        }
        if(id==u"project.recoveryGenerations"){
            const auto type=QJsonDocument::fromJson(payload.toByteArray()).object()["recordType"].toString();
            if(type==u"generation"){PackageRecoveryGenerationArchive archive;if(!PackageRecoveryGenerationPackageCodec::decodeGeneration(payload,&archive))return fail(why,"CAPTURE_RECORD_TYPE_INVALID");
                if(!declaredSecretRefs.contains(archive.original.targetKeyReference))return fail(why,"STAGING_SECRET_REFERENCE_UNDECLARED");}
        }
        ++records; typedDigest.addData(id.toString().toUtf8()); typedDigest.addData(QByteArrayView("\0", 1));
        typedDigest.addData(payload); typedDigest.addData(QByteArrayView("\n", 1));
        return true;
    };
    if (!EncryptedPackageCaptureVerifier::visitAuthenticated(source, frozenKey.view(), m_impl->registry,
        visitor, &manifest, checked, m_impl->limits.capture, error)) return false;
    for (const auto &reference : requiredSecretRefs)
        if (!manifest.externalSecretRefs.contains(reference))
            return fail(error, "STAGING_SECRET_REFERENCE_UNDECLARED");
    PackageImportPreflightReport report;
    report.artifact = ref; report.sourceIdentityDomainId = manifest.sourceIdentityDomainId;
    report.manifestSha256 = QCryptographicHash::hash(PackageManifestCodec::encode(manifest), QCryptographicHash::Sha256).toHex();
    report.validatedRecords = records; report.externalSecretRefs = manifest.externalSecretRefs;
    report.unresolvedPrerequisites = {QStringLiteral("TARGET_IDENTITY_CONFLICT_PLAN_REQUIRED"),
        QStringLiteral("CROSS_MODULE_REFERENCE_AND_DRAFT_REVIEW_REQUIRED"),
        QStringLiteral("RECOVERY_COMMIT_IMPLEMENTATION_REQUIRED")};
    if (!report.externalSecretRefs.isEmpty()) report.unresolvedPrerequisites.push_back(QStringLiteral("EXTERNAL_SECRET_DEPENDENCIES_UNRESOLVED"));
    const QJsonObject validation{{u"schemaVersion"_s, 1}, {u"sourceArtifactSha256"_s, QString::fromLatin1(ref.encryptedSha256)},
        {u"manifestSha256"_s, QString::fromLatin1(report.manifestSha256)}, {u"validatedRecords"_s, QString::number(records)},
        {u"typedRecordSha256"_s, QString::fromLatin1(typedDigest.result().toHex())}, {u"commitEligible"_s, false}};
    report.validationReportSha256 = digestJson(validation);
    const QJsonObject staging{{u"schemaVersion"_s, 1}, {u"artifactId"_s, ref.artifactId}, {u"ownerActorId"_s, ref.ownerActorId},
        {u"sourceArtifactSha256"_s, QString::fromLatin1(ref.encryptedSha256)}, {u"manifestSha256"_s, QString::fromLatin1(report.manifestSha256)},
        {u"validationReportSha256"_s, QString::fromLatin1(report.validationReportSha256)},
        {u"externalSecretRefs"_s, QJsonArray::fromStringList(report.externalSecretRefs)},
        {u"unresolvedPrerequisites"_s, QJsonArray::fromStringList(report.unresolvedPrerequisites)}, {u"commitEligible"_s, false}};
    report.stagingReportSha256 = digestJson(staging);
    if (!checked.check(error)) return false;
    *out = std::move(report);
    return true;
}

bool PackageImportStaging::visitRecoveryRecords(const OwnedPackageArtifactRef &reference,QByteArrayView key,
    const PackageCaptureControl &control,const AuthenticatedPackageRecordVisitor &visitor,QString *error) const {
    const FrozenPackageKey frozenKey(key);const auto ref=reference;
    if(!frozenKey.valid()||!visitor)return fail(error,"RECOVERY_RECORD_VISITOR_INVALID");
    auto checked=control;
    if(checked.deadline.isForever()||checked.deadline.remainingTime()>m_impl->limits.maximumDurationMs)checked.deadline=QDeadlineTimer(m_impl->limits.maximumDurationMs);
    QFile source;
    {
        // Hold only the opened private descriptor across the synchronous crypto
        // visitor. No staging lock or writable pathname escapes into SQL work.
        QMutexLocker lock(&m_impl->mutex);
        if(!m_impl->verify(ref,checked,error)||!m_impl->openFile(m_impl->cipher(ref.artifactId),&source,m_impl->limits.maximumArtifactBytes,error))return false;
    }
    checked.expectedEncryptedSha256=ref.encryptedSha256;
    const auto prior=checked.validateAuthenticatedManifest;QSet<QString> declaredRefs;
    checked.validateAuthenticatedManifest=[&](const PackageManifest &m,QString *why){
        if(m.formatVersion!=2||m.scope!=PackageScope::Instance||m.packageType!=PackageCoverage::FullBackup)return fail(why,"STAGING_INSTANCE_BACKUP_REQUIRED");
        if(!m_impl->limits.acceptedSourceSchemaVersions.contains(m.sourceSchemaVersion))return fail(why,"STAGING_SOURCE_SCHEMA_UNSUPPORTED");
        // A deployment preflight allowlist cannot authorize replay of a newer
        // format than the source catalog knows how to validate. Check this
        // authenticated manifest before exposing any records to the visitor.
        if(!supportsPackageRecoverySourceSchema(m.sourceSchemaVersion))return fail(why,"STAGING_SOURCE_SCHEMA_UNSUPPORTED");
        if(!m.unmetDependencies.isEmpty())return fail(why,"STAGING_REFERENCE_INCOMPLETE");
        declaredRefs=QSet<QString>(m.externalSecretRefs.cbegin(),m.externalSecretRefs.cend());return !prior||prior(m,why);
    };
    PackageManifest manifest;
    if(!EncryptedPackageCaptureVerifier::visitAuthenticated(source,frozenKey.view(),m_impl->registry,[&](QStringView id,QByteArrayView original,QString *why){
        if(id==u"identity.accounts"){IdentityPackageRecord r;if(!IdentityPackageCodec::decode(original,IdentityPackageImportMode::SameIdentityDomainRestore,{},&r))return fail(why,"CAPTURE_RECORD_TYPE_INVALID");
            if(r.password&&!declaredRefs.contains(r.password->pepperRef))return fail(why,"STAGING_SECRET_REFERENCE_UNDECLARED");}
        if(id==u"project.recoveryGenerations"&&QJsonDocument::fromJson(original.toByteArray()).object()["recordType"]==QJsonValue("generation")){
            PackageRecoveryGenerationArchive r;if(!PackageRecoveryGenerationPackageCodec::decodeGeneration(original,&r))return fail(why,"CAPTURE_RECORD_TYPE_INVALID");
            if(!declaredRefs.contains(r.original.targetKeyReference))return fail(why,"STAGING_SECRET_REFERENCE_UNDECLARED");}
        return checked.check(why)&&visitor(id,original,why)&&checked.check(why);
    },&manifest,checked,m_impl->limits.capture,error))return false;
    return checked.check(error);
}

bool PackageImportStaging::remove(const OwnedPackageArtifactRef &ref, QString *error) {
    QMutexLocker locker(&m_impl->mutex);
    if (!m_impl->readMetadata(ref, nullptr, error, false)) return false;
    if (!m_impl->unlink(m_impl->cipher(ref.artifactId))) return fail(error, "STAGING_CLEANUP_FAILED");
    if (!m_impl->unlink(m_impl->metadata(ref.artifactId))) return fail(error, "STAGING_CLEANUP_FAILED");
    return m_impl->syncDirectory() || fail(error, "STAGING_CLEANUP_FAILED");
}

bool PackageImportStaging::analyseRecoverySource(const OwnedPackageArtifactRef &reference,
    QByteArrayView key,const PackageCaptureControl &control,const PackageRecoveryCatalogLimits &limits,
    PackageRecoverySourceAnalysis *out,QString *error) const {
    const FrozenPackageKey frozenKey(key);
    const auto ref=reference;
    if(out)*out={};if(!out)return fail(error,"RECOVERY_SOURCE_ANALYSIS_REQUIRED");
    if(!frozenKey.valid())return fail(error,"CAPTURE_KEY_OR_LIMITS_INVALID");
    auto checked=control;
    if(checked.deadline.isForever()||checked.deadline.remainingTime()>m_impl->limits.maximumDurationMs)
        checked.deadline=QDeadlineTimer(m_impl->limits.maximumDurationMs);
    PackageImportPreflightReport preflightReport;
    // Preserve the already-Staged immutable preflight digest algorithm exactly.
    // Both passes bind the same full ciphertext SHA, so replacement cannot
    // substitute another manifest between preflight and catalog projection.
    if(!preflight(ref,frozenKey.view(),checked,&preflightReport,error))return false;
    QMutexLocker locker(&m_impl->mutex);
    if(!m_impl->verify(ref,checked,error))return false;
    QFile source;if(!m_impl->openFile(m_impl->cipher(ref.artifactId),&source,m_impl->limits.maximumArtifactBytes,error))return false;
    checked.expectedEncryptedSha256=ref.encryptedSha256;
    const auto previous=checked.validateAuthenticatedManifest;
    checked.validateAuthenticatedManifest=[&](const PackageManifest &manifest,QString *why){
        if(manifest.formatVersion!=PackageManifest::CurrentFormatVersion||manifest.scope!=PackageScope::Instance
            ||manifest.packageType!=PackageCoverage::FullBackup)return fail(why,"STAGING_INSTANCE_BACKUP_REQUIRED");
        if(!m_impl->limits.acceptedSourceSchemaVersions.contains(manifest.sourceSchemaVersion))return fail(why,"STAGING_SOURCE_SCHEMA_UNSUPPORTED");
        return !previous||previous(manifest,why);
    };
    PackageRecoverySourceAnalysis analysis;analysis.preflight=std::move(preflightReport);
    if(!PackageRecoverySourceCatalogBuilder::build(source,frozenKey.view(),m_impl->registry,checked,m_impl->limits.capture,
        limits,&analysis.manifest,&analysis.catalog,error))return false;
    const auto manifestHash=QCryptographicHash::hash(PackageManifestCodec::encode(analysis.manifest),QCryptographicHash::Sha256).toHex();
    quint64 records=0;
    for(const auto &participant:analysis.catalog.participants){
        if(participant.recordCount>std::numeric_limits<quint64>::max()-records)return fail(error,"RECOVERY_PARTICIPANT_COUNT_OVERFLOW");records+=participant.recordCount;
    }
    if(manifestHash!=analysis.preflight.manifestSha256||records!=analysis.preflight.validatedRecords
        ||analysis.manifest.sourceIdentityDomainId!=analysis.preflight.sourceIdentityDomainId)
        return fail(error,"RECOVERY_SOURCE_PREFLIGHT_BINDING_MISMATCH");
    if(!checked.check(error))return false;*out=std::move(analysis);return true;
}

bool PackageImportStaging::pruneExcept(const QSet<QString> &live, QString *error) {
    QMutexLocker locker(&m_impl->mutex);
    for (const auto &id : live) if (!opaqueId(id)) return fail(error, "STAGING_ARTIFACT_REFERENCE_INVALID");
    QStringList entries;
    if (!m_impl->names(&entries, error)) return false;
    for (const auto &name : entries) {
        const auto id = name.section(u'.', 0, 0);
        if (!name.startsWith(u".upload-")
            && !(opaqueId(id) && (name.endsWith(u".cipher") || name.endsWith(u".json"))))
            return fail(error, "STAGING_DIRECTORY_INVALID");
        // unlinkat never follows a link even when cleaning a corrupted artifact.
        if (!live.contains(id) && !m_impl->unlink(name)) return fail(error, "STAGING_CLEANUP_FAILED");
    }
    return m_impl->syncDirectory() || fail(error, "STAGING_CLEANUP_FAILED");
}
int PackageImportStaging::maximumDurationMs() const { return m_impl->limits.maximumDurationMs; }
quint32 PackageImportStaging::maximumArtifacts() const { return m_impl->limits.maximumArtifacts; }
} // namespace powercommscada::project
