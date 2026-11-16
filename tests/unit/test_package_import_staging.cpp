#include "powercommscada/project/PackageImportPreparationService.h"
#include "powercommscada/project/ProductionPackageParticipants.h"
#include "powercommscada/project/ProductionPackagePayloadValidator.h"
#include "powercommscada/project/ProjectPackageCodec.h"
#include "powercommscada/project/IdentityPackageCodec.h"
#include <QBuffer>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>
#include <functional>
#include <QtEndian>
#include <openssl/evp.h>
#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

using namespace powercommscada;
using namespace project;
using persistence::DbErrorCode;
using persistence::DbResult;

namespace {
const QByteArray Key(32, '\x37');
const auto Now = QDateTime::fromString(QStringLiteral("2026-10-13T04:00:00.000Z"), Qt::ISODateWithMs);
const PackageOperationActor Actor{QStringLiteral("human-1"), QStringLiteral("d1987e02-0837-4d5a-96cf-3c7a1654e6b4"), 9};
PackageCaptureControl authorized() {
    PackageCaptureControl control;
    control.authorize = [](QString *) { return true; };
    return control;
}
PackageParticipantRegistry registry(quint32 source = 31) {
    PackageParticipantRegistry result;
    for (const auto &descriptor : productionPackageParticipantDescriptors())
        if (descriptor.introducedSourceSchemaVersion <= source) result.add(descriptor);
    return result;
}
QByteArray record() {
    return ProjectPackageCodec::encode({QStringLiteral("project-a"), QStringLiteral("private-name"),
        ProjectStatus::PendingActivation, {}, 7, Now, Now});
}
QByteArray capture(const QString &directory, quint32 source = 31, bool invalidType = false,
                   bool includeAccount = false, bool declarePepper = true, bool laterInvalidAccount = false) {
    const auto participants = registry(source);
    QString error;
    const auto path = QDir(directory).filePath(QStringLiteral("capture-%1-%2-%3-%4-%5")
        .arg(source).arg(invalidType).arg(includeAccount).arg(declarePepper).arg(laterInvalidAccount));
    auto writer = EncryptedPackageCaptureWriter::open(path, Key, participants, {}, &error);
    if (!writer) return {};
    const auto payload = invalidType ? QByteArray("{\"schemaVersion\":999,\"recordType\":\"project\"}") : record();
    if (!writer->append(QStringLiteral("project.metadata"), payload, &error)) return {};
    QByteArray accountPayload;
    if (includeAccount) {
        IdentityPackageRecord account;
        account.user = {QStringLiteral("user-a"), QStringLiteral("sourceuser"), QStringLiteral("sourceuser"),
            QStringLiteral("Private account"), false, true, 4, 6, Now, Now};
        account.password = identity::StoredPasswordHash{identity::PasswordHasher::algorithmId(),
            identity::PasswordHasher::formatVersion(), 600000, QByteArray(16, 's'), QByteArray(32, 'h'),
            QStringLiteral("identity.password.pepper.v1")};
        accountPayload = IdentityPackageCodec::encode(account, IdentityPackageExportMode::EncryptedSensitive, &error);
        if (accountPayload.isEmpty() || !writer->append(QStringLiteral("identity.accounts"), accountPayload, &error)) return {};
    }
    const QByteArray laterAccount("{\"recordType\":\"identityAccount\",\"schemaVersion\":999}");
    if (laterInvalidAccount && (!includeAccount
        || !writer->append(QStringLiteral("identity.accounts"), laterAccount, &error))) return {};
    PackageManifest manifest;
    manifest.packageId = QStringLiteral("package-1"); manifest.formatVersion = 2;
    manifest.scope = PackageScope::Instance; manifest.packageType = PackageCoverage::FullBackup;
    manifest.producerVersion = QStringLiteral("test"); manifest.sourceDeploymentId = QStringLiteral("source-1");
    manifest.sourceIdentityDomainId = QStringLiteral("identity-source-1"); manifest.exportBoundaryUtc = Now;
    manifest.sourceSchemaVersion = source;
    manifest.security = {true, QStringLiteral("AES-256-GCM"), QStringLiteral("package.key.v1")};
    if (declarePepper) manifest.externalSecretRefs = {QStringLiteral("identity.password.pepper.v1")};
    const auto empty = QCryptographicHash::hash(QByteArray{}, QCryptographicHash::Sha256).toHex();
    const auto content = QCryptographicHash::hash(payload + '\n', QCryptographicHash::Sha256).toHex();
    manifest.projects = {{QStringLiteral("project-a"), {}, 7, {}, content}};
    const auto identityHash = includeAccount ? QCryptographicHash::hash(accountPayload + '\n'
        + (laterInvalidAccount ? laterAccount + '\n' : QByteArray{}), QCryptographicHash::Sha256).toHex() : empty;
    manifest.identitySnapshot = {includeAccount ? quint64(laterInvalidAccount ? 2 : 1) : quint64(0), 0, 0, identityHash, identityHash};
    manifest.entries = writer->entries();
    for (const auto &descriptor : participants.descriptors())
        manifest.modules.append({descriptor.participantId, productionPackageParticipantSchemaVersion(descriptor,manifest.sourceSchemaVersion), true});
    for (const auto &entry : manifest.entries)
        manifest.watermarks.append({entry.participantId, {}, {}, {}, 0, entry.recordCount, entry.sha256});
    if (!writer->finish(manifest, &error)) return {};
    QFile file(path); if (!file.open(QIODevice::ReadOnly)) return {};
    return file.readAll();
}
bool upload(PackageImportStaging &store, QByteArray bytes, OwnedPackageArtifactRef *ref, QString *error = nullptr) {
    QBuffer source(&bytes); source.open(QIODevice::ReadOnly);
    return store.upload(Actor.subjectId, source, authorized(), ref, error);
}
QByteArray authenticatedMalformedManifest(QByteArray source) {
    using Cipher = std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)>;
    if (source.size() < 43) return {};
    auto header = source.first(20); auto tag = source.last(16);
    Cipher decrypt(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
    int length = 0, tail = 0;
    QByteArray plain(source.size(), Qt::Uninitialized);
    if (!decrypt || EVP_DecryptInit_ex(decrypt.get(), EVP_aes_256_gcm(), nullptr,
        reinterpret_cast<const unsigned char *>(Key.constData()), reinterpret_cast<const unsigned char *>(header.constData() + 8)) != 1
        || EVP_DecryptUpdate(decrypt.get(), nullptr, &length, reinterpret_cast<const unsigned char *>(header.constData()), header.size()) != 1
        || EVP_DecryptUpdate(decrypt.get(), reinterpret_cast<unsigned char *>(plain.data()), &length,
            reinterpret_cast<const unsigned char *>(source.constData() + 20), source.size() - 36) != 1
        || EVP_CIPHER_CTX_ctrl(decrypt.get(), EVP_CTRL_GCM_SET_TAG, 16, tag.data()) != 1
        || EVP_DecryptFinal_ex(decrypt.get(), reinterpret_cast<unsigned char *>(plain.data() + length), &tail) != 1) return {};
    plain.resize(length + tail);
    qsizetype offset = 0; bool changed = false;
    while (offset + 7 <= plain.size()) {
        const auto idLength = qFromBigEndian<quint16>(plain.constData() + offset + 1);
        const auto payloadLength = qFromBigEndian<quint32>(plain.constData() + offset + 3);
        if (offset + 7 + idLength + payloadLength > plain.size()) return {};
        if (plain[offset] == 2) {
            auto object = QJsonDocument::fromJson(plain.mid(offset + 7, payloadLength)).object();
            object.insert(QStringLiteral("unknownRootField"), true);
            const auto replacement = QJsonDocument(object).toJson(QJsonDocument::Compact);
            plain.replace(offset + 7, payloadLength, replacement);
            qToBigEndian(static_cast<quint32>(replacement.size()), plain.data() + offset + 3);
            changed = true; break;
        }
        offset += 7 + idLength + payloadLength;
    }
    if (!changed) return {};
    header[8] ^= 1; // Test-only distinct nonce, never reuse original ciphertext nonce.
    Cipher encrypt(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
    QByteArray cipher(plain.size() + 16, Qt::Uninitialized);
    if (!encrypt || EVP_EncryptInit_ex(encrypt.get(), EVP_aes_256_gcm(), nullptr,
        reinterpret_cast<const unsigned char *>(Key.constData()), reinterpret_cast<const unsigned char *>(header.constData() + 8)) != 1
        || EVP_EncryptUpdate(encrypt.get(), nullptr, &length, reinterpret_cast<const unsigned char *>(header.constData()), header.size()) != 1
        || EVP_EncryptUpdate(encrypt.get(), reinterpret_cast<unsigned char *>(cipher.data()), &length,
            reinterpret_cast<const unsigned char *>(plain.constData()), plain.size()) != 1
        || EVP_EncryptFinal_ex(encrypt.get(), reinterpret_cast<unsigned char *>(cipher.data() + length), &tail) != 1
        || EVP_CIPHER_CTX_ctrl(encrypt.get(), EVP_CTRL_GCM_GET_TAG, 16, tag.data()) != 1) return {};
    cipher.resize(length + tail);
    return header + cipher + tag;
}
template<class T> DbResult<T> failure(const char *code) {
    return DbResult<T>::failure({DbErrorCode::Conflict, QStringLiteral("测试拒绝"), QString::fromLatin1(code), false});
}
class Jobs final : public IPackageJobRepository {
public:
    QVector<PackageJob> rows;
    QVector<PackageJobState> transitions;
    QVector<identity::audit::AuditContext> auditContexts;
    std::function<void(PackageJobState)> beforeTransition;
    bool retainedFails = false, reconcileFails = false;
    bool forgedRetainedOwner = false;
    bool perturbFind = false;
    DbResult<PackageJob> createUploaded(const PackageJobCreate &create) override {
        if (!validatePackageJobCreate(create)) return failure<PackageJob>("INVALID_CREATE");
        for (const auto &job : rows) if (job.operationId == create.operationId) {
            if (job.actorId != create.actorId || job.artifactId != create.artifact.artifactId
                || job.artifactSha256 != create.artifact.encryptedSha256) return failure<PackageJob>("OPERATION_CONFLICT");
            return DbResult<PackageJob>::success(job);
        }
        for (const auto &job : rows) if (job.artifactId == create.artifact.artifactId)
            return failure<PackageJob>("PACKAGE_ARTIFACT_ALREADY_ASSOCIATED");
        if (!identity::audit::validateAuditContext(create.auditContext)) return failure<PackageJob>("INVALID_AUDIT_CONTEXT");
        PackageJob job;
        job.jobId = create.jobId; job.operationId = create.operationId; job.actorId = create.actorId;
        job.artifactId = create.artifact.artifactId; job.artifactSha256 = create.artifact.encryptedSha256;
        job.rowVersion = 1; job.createdAtUtc = job.updatedAtUtc = Now;
        rows.append(job); return DbResult<PackageJob>::success(job);
    }
    DbResult<std::optional<PackageJob>> find(QStringView id, QStringView actor) override {
        QVector<QString> perturbation;
        if (perturbFind)
            for (int index = 0; index != 8; ++index) perturbation.append(QString(id.size(), u'z'));
        for (const auto &job : rows) if (job.jobId == id && job.actorId == actor)
            return DbResult<std::optional<PackageJob>>::success(job);
        return DbResult<std::optional<PackageJob>>::success(std::nullopt);
    }
    DbResult<PackageJob> transition(const PackageJobTransition &request) override {
        if (beforeTransition) beforeTransition(request.nextState);
        for (auto &job : rows) if (job.jobId == request.jobId) {
            PackageJob updated; QString error;
            if (!applyPackageJobTransition(job, request, &updated, &error)) return failure<PackageJob>("CAS_CONFLICT");
            job = updated; transitions.append(job.state); auditContexts.append(request.auditContext);
            return DbResult<PackageJob>::success(job);
        }
        return failure<PackageJob>("NOT_FOUND");
    }
    DbResult<quint64> reconcileInterrupted() override {
        if (reconcileFails) return failure<quint64>("AUDIT_UNAVAILABLE");
        quint64 count = 0;
        for (auto &job : rows)
            if (job.state == PackageJobState::Validating || job.state == PackageJobState::Staged || job.state == PackageJobState::Committing) {
                auto request = PackageJobTransition{job.jobId, job.actorId, job.rowVersion, job.state, PackageJobState::Interrupted};
                PackageJob updated;
                if (!applyPackageJobTransition(job, request, &updated)) return failure<quint64>("RECONCILE_FAILED");
                job = updated; ++count;
            }
        return DbResult<quint64>::success(count);
    }
    DbResult<QVector<PackageJobArtifactReference>> retainedArtifacts(quint32 maximum) override {
        if (retainedFails) return failure<QVector<PackageJobArtifactReference>>("RETAINED_READ_UNAVAILABLE");
        QVector<PackageJobArtifactReference> references;
        for (const auto &job : rows) {
            if (job.state != PackageJobState::Uploaded && job.state != PackageJobState::Validating
                && job.state != PackageJobState::Staged && job.state != PackageJobState::Committing
                && job.state != PackageJobState::PendingActivation) continue;
            auto artifact = OwnedPackageArtifactRef{job.artifactId, job.actorId, job.artifactSha256};
            if (forgedRetainedOwner) artifact.ownerActorId = QStringLiteral("forged-owner");
            references.append({artifact, job.state});
        }
        if (!maximum || references.size() > maximum) return failure<QVector<PackageJobArtifactReference>>("PACKAGE_LIVE_ARTIFACT_LIMIT");
        return DbResult<QVector<PackageJobArtifactReference>>::success(references);
    }
};
class Authorization final : public IInstancePackageAuthorizationProvider {
public:
    bool permitted = true;
    int calls = 0;
    std::function<void()> duringRead;
    DbResult<CurrentInstancePackageAuthorization> readCurrent(QStringView, const PackageOperationActor &) override {
        ++calls; if (duringRead) duringRead();
        CurrentPackageSubject subject;
        subject.actor = Actor; subject.kind = PackageSubjectKind::HumanUser;
        subject.enabled = true; subject.sessionValid = true;
        subject.passwordChangeRequired = false; subject.sensitiveActionsAllowed = true;
        subject.sessionExpiresAtUtc = Now.addSecs(600);
        InstanceGrant grant{QStringLiteral("grant-1"), QStringLiteral("instance-1"), Actor.subjectId,
            PackageOperationAuthorization::requiredPermissions(InstancePackageOperation::BackupRestore),
            Actor.authzVersion, Now.addSecs(-60), Now.addSecs(600), permitted};
        return DbResult<CurrentInstancePackageAuthorization>::success({QStringLiteral("instance-1"), subject, {grant}});
    }
};
}

class TestPackageImportStaging : public QObject {
    Q_OBJECT
private slots:
    void authenticatedVisitorNeverReceivesWrongKeyOrTamperedRecords();
    void privateCipherSnapshotIgnoresSourceReplacement();
    void typedInvalidRecordNeverReachesVisitor();
    void authenticatedVisitorStopsAfterCancelRevocationAndTimeout();
    void persistentOwnedArtifactsContainOnlyCipherAndMetadata();
    void referencesTamperingAndSourceVersionsFailClosed();
    void recoveryReplayRejectsUnsupportedSourceEvenWhenPreflightAllowed();
    void missingDeclaredPepperRejectsAuthenticatedAccount();
    void fixedDirectoryHandleRejectsLinksAndMetadataForgery();
    void boundedStorageCancellationTimeoutAndRevocationCleanTemporaryFiles();
    void durablePreparationBindsEvidenceWithoutCommitQualification();
    void preparationCancellationCannotOwnIsolationLifecycleOrDeleteCipher();
    void rejectionCancellationAndInterruptionInvalidateArtifacts();
    void startupPreservesUploadedAndPendingActivationButClearsInterrupted();
    void startupReadAuditQuotaAndOwnedReferenceFailuresNeverDelete();
    void authenticatedMalformedManifestRejectsWithStableAuditCode();
    void memberIdentifiersCanAliasOutputsAndInvalidIdsStillClearThem();
};

void TestPackageImportStaging::authenticatedVisitorNeverReceivesWrongKeyOrTamperedRecords() {
    QTemporaryDir temp; auto original = capture(temp.path()); QVERIFY(!original.isEmpty());
    const auto participants = registry();
    for (int variant = 0; variant != 4; ++variant) {
        auto bytes = original; auto key = Key;
        if (variant == 0) key[0] ^= 1;
        if (variant == 1) bytes[bytes.size() - 1] ^= 1;
        if (variant == 2) bytes.truncate(bytes.size() - 1);
        if (variant == 3) bytes.append('x');
        QBuffer source(&bytes); source.open(QIODevice::ReadOnly);
        int visited = 0; PackageManifest manifest; QString error;
        QVERIFY(!EncryptedPackageCaptureVerifier::visitAuthenticated(source, key, participants,
            [&](QStringView, QByteArrayView, QString *) { ++visited; return true; }, &manifest, authorized(), {}, &error));
        QCOMPARE(visited, 0); QVERIFY(manifest.packageId.isEmpty());
    }
}

void TestPackageImportStaging::privateCipherSnapshotIgnoresSourceReplacement() {
    QTemporaryDir temp; auto bytes = capture(temp.path()); QVERIFY(!bytes.isEmpty());
    QBuffer source(&bytes); source.open(QIODevice::ReadOnly);
    auto gate = authorized();
    gate.expectedEncryptedSha256 = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
    gate.validateAuthenticatedManifest = [&](const PackageManifest &, QString *) { bytes.fill('x'); return true; };
    int visited = 0; PackageManifest manifest;
    QVERIFY(EncryptedPackageCaptureVerifier::visitAuthenticated(source, Key, registry(),
        [&](QStringView id, QByteArrayView payload, QString *) {
            ++visited; return id == u"project.metadata" && payload == QByteArrayView(record());
        }, &manifest, gate));
    QCOMPARE(visited, 1); QCOMPARE(manifest.sourceIdentityDomainId, QStringLiteral("identity-source-1"));
}

void TestPackageImportStaging::typedInvalidRecordNeverReachesVisitor() {
    QTemporaryDir temp; auto bytes = capture(temp.path(), 31, true); QVERIFY(!bytes.isEmpty());
    QBuffer source(&bytes); source.open(QIODevice::ReadOnly);
    int visited = 0; PackageManifest manifest; QString error;
    QVERIFY(!EncryptedPackageCaptureVerifier::visitAuthenticated(source, Key, registry(),
        [&](QStringView, QByteArrayView, QString *) { ++visited; return true; }, &manifest, authorized(), {}, &error));
    QCOMPARE(error, QStringLiteral("CAPTURE_RECORD_TYPE_INVALID")); QCOMPARE(visited, 0);
    for (const auto &descriptor : productionPackageParticipantDescriptors())
        QVERIFY(!validateProductionPackagePayload(descriptor.participantId, QByteArrayView("{}", 2)));
    QVERIFY(!validateProductionPackagePayload(QStringLiteral("unknown"), record()));
}

void TestPackageImportStaging::authenticatedVisitorStopsAfterCancelRevocationAndTimeout() {
    QTemporaryDir temp; const auto original = capture(temp.path()); QVERIFY(!original.isEmpty());
    for (int scenario = 0; scenario != 3; ++scenario) {
        auto bytes = original; QBuffer source(&bytes); source.open(QIODevice::ReadOnly);
        auto gate = authorized(); bool stopped = false; int visited = 0;
        gate.isCancelled = [&] { return scenario == 0 && stopped; };
        gate.authorize = [&](QString *) { return !(scenario == 1 && stopped); };
        PackageManifest manifest; QString error;
        QVERIFY(!EncryptedPackageCaptureVerifier::visitAuthenticated(source, Key, registry(),
            [&](QStringView, QByteArrayView, QString *) {
                ++visited; stopped = true;
                if (scenario == 2) gate.deadline = QDeadlineTimer(0);
                return true;
            }, &manifest, gate, {}, &error));
        QCOMPARE(visited, 1); QVERIFY(manifest.packageId.isEmpty());
        QCOMPARE(error, scenario == 0 ? QStringLiteral("CAPTURE_CANCELLED")
            : scenario == 1 ? QStringLiteral("CAPTURE_AUTHORIZATION_REVOKED") : QStringLiteral("CAPTURE_TIMEOUT"));
    }
}

void TestPackageImportStaging::persistentOwnedArtifactsContainOnlyCipherAndMetadata() {
    QTemporaryDir temp; const auto bytes = capture(temp.path()); QVERIFY(!bytes.isEmpty());
    const auto root = QDir(temp.path()).filePath(QStringLiteral("private"));
    auto store = PackageImportStaging::open(root, registry()); QVERIFY(store);
    OwnedPackageArtifactRef ref; QVERIFY(upload(*store, bytes, &ref));
    QCOMPARE(ref.ownerActorId, Actor.subjectId); QCOMPARE(ref.artifactId.size(), 32);
    QCOMPARE(ref.encryptedSha256, QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
    store.reset(); store = PackageImportStaging::open(root, registry()); QVERIFY(store);
    QVERIFY(store->verifyOwnership(ref, authorized()));
    PackageImportPreflightReport report; QVERIFY(store->preflight(ref, Key, authorized(), &report));
    QVERIFY(!report.commitEligible); QCOMPARE(report.validatedRecords, quint64(1));
    QCOMPARE(report.externalSecretRefs, QStringList{QStringLiteral("identity.password.pepper.v1")});
    QVERIFY(report.unresolvedPrerequisites.contains(QStringLiteral("EXTERNAL_SECRET_DEPENDENCIES_UNRESOLVED")));
    QCOMPARE(report.manifestSha256.size(), 64); QCOMPARE(report.validationReportSha256.size(), 64); QCOMPARE(report.stagingReportSha256.size(), 64);
    const auto entries = QDir(root).entryInfoList(QDir::Files | QDir::NoDotAndDotDot);
    QCOMPARE(entries.size(), 2);
    for (const auto &entry : entries) {
        QVERIFY(!(entry.permissions() & (QFile::ReadGroup | QFile::WriteGroup | QFile::ReadOther | QFile::WriteOther)));
        QFile file(entry.filePath()); QVERIFY(file.open(QIODevice::ReadOnly));
        const auto content = file.readAll(); QVERIFY(!content.contains("private-name")); QVERIFY(!content.contains("identity.password.pepper.v1"));
        QVERIFY(!content.contains(Key));
    }
    QVERIFY(!(QFileInfo(root).permissions() & (QFile::ReadGroup | QFile::WriteGroup | QFile::ExeGroup | QFile::ReadOther | QFile::WriteOther | QFile::ExeOther)));
    QVERIFY(store->remove(ref)); QVERIFY(QDir(root).isEmpty());
}

void TestPackageImportStaging::referencesTamperingAndSourceVersionsFailClosed() {
    QTemporaryDir temp; const auto root = QDir(temp.path()).filePath(QStringLiteral("private"));
    const auto participants = registry(100);
    auto store = PackageImportStaging::open(root, participants); QVERIFY(store);
    OwnedPackageArtifactRef ref; QVERIFY(upload(*store, capture(temp.path(), 30), &ref));
    PackageImportPreflightReport report; QString error;
    QVERIFY(store->preflight(ref, Key, authorized(), &report)); // Older 31-participant archive with current 33 registry.
    auto forged = ref; forged.ownerActorId = QStringLiteral("another-human");
    QVERIFY(!store->preflight(forged, Key, authorized(), &report));
    forged = ref; forged.artifactId = QStringLiteral("../outside");
    QVERIFY(!store->verifyOwnership(forged, authorized()));
    forged = ref; forged.encryptedSha256.fill('0'); QVERIFY(!store->verifyOwnership(forged, authorized()));
    QVERIFY(!store->preflight(ref, QByteArray(32, '\0'), authorized(), &report)); QVERIFY(report.manifestSha256.isEmpty());
    QFile cipher(QDir(root).filePath(ref.artifactId + QStringLiteral(".cipher")));
    QVERIFY(cipher.open(QIODevice::ReadWrite)); QVERIFY(cipher.seek(25)); const auto byte = cipher.read(1); QVERIFY(cipher.seek(25));
    QVERIFY(cipher.write(QByteArray(1, byte[0] ^ 1)) == 1); cipher.close();
    QVERIFY(!store->preflight(ref, Key, authorized(), &report, &error)); QCOMPARE(error, QStringLiteral("STAGING_ARTIFACT_DIGEST_MISMATCH"));
    QVERIFY(store->remove(ref));
    auto future = capture(temp.path(), 100); QVERIFY(!future.isEmpty());
    // Prove this is an authenticated, structurally valid future-version input
    // with every currently known descriptor. The staging policy must reject
    // its source version rather than an unrelated unknown-participant shape.
    QBuffer futureSource(&future); QVERIFY(futureSource.open(QIODevice::ReadOnly));
    PackageManifest authenticated; int visited = 0;
    QVERIFY(EncryptedPackageCaptureVerifier::visitAuthenticated(futureSource, Key, participants,
        [&](QStringView, QByteArrayView, QString *) { ++visited; return true; }, &authenticated, authorized(), {}, &error));
    QCOMPARE(authenticated.sourceSchemaVersion, quint32(100)); QCOMPARE(visited, 1);
    QVERIFY(upload(*store, future, &ref));
    QVERIFY(!store->preflight(ref, Key, authorized(), &report, &error)); QCOMPARE(error, QStringLiteral("STAGING_SOURCE_SCHEMA_UNSUPPORTED"));
    QVERIFY(report.validationReportSha256.isEmpty()); QVERIFY(report.stagingReportSha256.isEmpty());
    QVERIFY(store->remove(ref));
}

void TestPackageImportStaging::recoveryReplayRejectsUnsupportedSourceEvenWhenPreflightAllowed() {
    QTemporaryDir temp; QVERIFY(temp.isValid());
    PackageImportStagingLimits limits; limits.acceptedSourceSchemaVersions = {36, 58, 59};
    QString openError;
    auto store=PackageImportStaging::open(QDir(temp.path()).filePath("private"),registry(59),limits,&openError); QVERIFY2(store,qPrintable(openError));
    for (const quint32 version : {quint32(36),quint32(58),quint32(59)}) {
        const auto bytes=capture(temp.path(),version); QVERIFY(!bytes.isEmpty());
        OwnedPackageArtifactRef ref; QVERIFY(upload(*store,bytes,&ref));
        PackageImportPreflightReport report; QString error;
        QVERIFY2(store->preflight(ref,Key,authorized(),&report,&error),qPrintable(error)); QVERIFY(!report.commitEligible);
        int visited=0;
        const bool ok=store->visitRecoveryRecords(ref,Key,authorized(),[&](QStringView,QByteArrayView,QString*){++visited;return true;},&error);
        if(version==36) { QVERIFY2(ok,qPrintable(error)); QCOMPARE(visited,1); }
        else { QVERIFY(!ok); QCOMPARE(visited,0); QCOMPARE(error,QStringLiteral("STAGING_SOURCE_SCHEMA_UNSUPPORTED")); }
        QVERIFY(store->remove(ref));
    }
}

void TestPackageImportStaging::missingDeclaredPepperRejectsAuthenticatedAccount() {
    QTemporaryDir temp; auto store = PackageImportStaging::open(QDir(temp.path()).filePath(QStringLiteral("private")), registry()); QVERIFY(store);
    OwnedPackageArtifactRef missing;
    // A later malformed account would yield RECORD_TYPE_INVALID if visited;
    // the first actual undeclared pepper must stop before that record.
    const auto bytes = capture(temp.path(), 31, false, true, false, true); QVERIFY(!bytes.isEmpty());
    QVERIFY(upload(*store, bytes, &missing));
    PackageImportPreflightReport report; QString error;
    QVERIFY(!store->preflight(missing, Key, authorized(), &report, &error));
    QCOMPARE(error, QStringLiteral("STAGING_SECRET_REFERENCE_UNDECLARED")); QVERIFY(report.manifestSha256.isEmpty());
    QVERIFY(store->remove(missing));
    OwnedPackageArtifactRef declared;
    QVERIFY(upload(*store, capture(temp.path(), 31, false, true, true), &declared));
    QVERIFY(store->preflight(declared, Key, authorized(), &report, &error));
    QCOMPARE(report.validatedRecords, quint64(2)); QVERIFY(!report.commitEligible);
    QVERIFY(report.externalSecretRefs.contains(QStringLiteral("identity.password.pepper.v1")));
    QVERIFY(store->remove(declared));
}

void TestPackageImportStaging::fixedDirectoryHandleRejectsLinksAndMetadataForgery() {
#ifdef Q_OS_UNIX
    QTemporaryDir temp; const auto root = QDir(temp.path()).filePath(QStringLiteral("private"));
    auto store = PackageImportStaging::open(root, registry()); QVERIFY(store);
    OwnedPackageArtifactRef ref; QVERIFY(upload(*store, capture(temp.path()), &ref));
    const auto metadataPath = QDir(root).filePath(ref.artifactId + QStringLiteral(".json"));
    QFile metadata(metadataPath); QVERIFY(metadata.open(QIODevice::ReadOnly)); const auto original = metadata.readAll(); metadata.close();
    auto writeMetadata = [&](QByteArray bytes) {
        QFile file(metadataPath); return file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(bytes) == bytes.size();
    };
    auto object = QJsonDocument::fromJson(original).object(); object["ownerActorId"] = "forged-owner";
    QVERIFY(writeMetadata(QJsonDocument(object).toJson(QJsonDocument::Compact)));
    QVERIFY(!store->verifyOwnership(ref, authorized()));
    object = QJsonDocument::fromJson(original).object(); object["encryptedSha256"] = QString(64, u'0');
    QVERIFY(writeMetadata(QJsonDocument(object).toJson(QJsonDocument::Compact)));
    QVERIFY(!store->verifyOwnership(ref, authorized()));
    QVERIFY(writeMetadata(QByteArray(1025, 'x'))); QVERIFY(!store->verifyOwnership(ref, authorized()));
    QVERIFY(writeMetadata(original));
    const auto linkPath = QDir(temp.path()).filePath(QStringLiteral("metadata-link"));
    QVERIFY(::link(metadataPath.toUtf8().constData(), linkPath.toUtf8().constData()) == 0);
    QVERIFY(!store->verifyOwnership(ref, authorized())); QVERIFY(QFile::remove(linkPath));
    const auto cipherPath = QDir(root).filePath(ref.artifactId + QStringLiteral(".cipher"));
    const auto moved = QDir(temp.path()).filePath(QStringLiteral("cipher-owned"));
    QVERIFY(QFile::rename(cipherPath, moved));
    QVERIFY(::symlink(moved.toUtf8().constData(), cipherPath.toUtf8().constData()) == 0);
    QVERIFY(!store->verifyOwnership(ref, authorized())); QVERIFY(QFile::remove(cipherPath)); QVERIFY(QFile::rename(moved, cipherPath));
    const auto retained = QDir(temp.path()).filePath(QStringLiteral("retained-private"));
    QVERIFY(QDir().rename(root, retained));
    const auto replacement = QDir(temp.path()).filePath(QStringLiteral("replacement")); QVERIFY(QDir().mkdir(replacement));
    QVERIFY(::symlink(replacement.toUtf8().constData(), root.toUtf8().constData()) == 0);
    QVERIFY(store->verifyOwnership(ref, authorized())); // Pinned directory, no lookup through replaced name.
    QVERIFY(store->remove(ref)); QVERIFY(QDir(retained).isEmpty()); QVERIFY(QDir(replacement).isEmpty());
    QVERIFY(!PackageImportStaging::open(root, registry()));
    QVERIFY(QFile::remove(root));
#else
    QString error; QVERIFY(!PackageImportStaging::open(QStringLiteral("C:/unsupported"), registry(), {}, &error));
#endif
}

void TestPackageImportStaging::boundedStorageCancellationTimeoutAndRevocationCleanTemporaryFiles() {
    QTemporaryDir temp; const auto bytes = capture(temp.path()); QVERIFY(!bytes.isEmpty());
    PackageImportStagingLimits limits; limits.maximumArtifactBytes = bytes.size() - 1; limits.maximumStoredBytes = bytes.size(); limits.maximumArtifacts = 1;
    const auto root = QDir(temp.path()).filePath(QStringLiteral("private"));
    auto store = PackageImportStaging::open(root, registry(), limits); QVERIFY(store);
    OwnedPackageArtifactRef ref; QString error; QVERIFY(!upload(*store, bytes, &ref, &error));
    QCOMPARE(error, QStringLiteral("STAGING_STORAGE_LIMIT")); QVERIFY(QDir(root).isEmpty());
    store.reset(); limits.maximumArtifactBytes = bytes.size(); store = PackageImportStaging::open(root, registry(), limits); QVERIFY(store);
    QVERIFY(upload(*store, bytes, &ref));
    OwnedPackageArtifactRef second; QVERIFY(!upload(*store, bytes, &second, &error));
    QCOMPARE(error, QStringLiteral("STAGING_STORAGE_LIMIT"));
    PackageImportPreflightReport report;
    for (int scenario = 0; scenario != 3; ++scenario) {
        auto gate = authorized();
        if (scenario == 0) gate.isCancelled = [] { return true; };
        if (scenario == 1) gate.deadline = QDeadlineTimer(0);
        if (scenario == 2) gate.authorize = [](QString *) { return false; };
        QVERIFY(!store->preflight(ref, Key, gate, &report, &error)); QVERIFY(report.manifestSha256.isEmpty());
        QCOMPARE(QDir(root).entryList(QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot).size(), 2);
    }
    int checked = 0; auto gate = authorized();
    gate.authorize = [&](QString *) { return ++checked < 5; };
    QVERIFY(!store->preflight(ref, Key, gate, &report, &error));
    QCOMPARE(error, QStringLiteral("CAPTURE_AUTHORIZATION_REVOKED"));
    QVERIFY(store->pruneExcept({})); QVERIFY(QDir(root).isEmpty());
}

void TestPackageImportStaging::durablePreparationBindsEvidenceWithoutCommitQualification() {
    QTemporaryDir temp; auto store = PackageImportStaging::open(QDir(temp.path()).filePath(QStringLiteral("private")), registry()); QVERIFY(store);
    Authorization provider; PackageOperationAuthorization authorization(provider, [] { return Now; }); Jobs jobs;
    PackageImportPreparationService service(QStringLiteral("instance-1"), *store, jobs, authorization);
    QVERIFY(service.reconcileInterrupted());
    auto bytes = capture(temp.path()); QBuffer source(&bytes); source.open(QIODevice::ReadOnly);
    OwnedPackageArtifactRef ref; QVERIFY(service.upload(Actor, source, nullptr, &ref));
    PackageJob job, repeated; QVERIFY(service.createUploaded(QStringLiteral("operation-1"), Actor, ref, nullptr, &job));
    QVERIFY(service.createUploaded(QStringLiteral("operation-1"), Actor, ref, nullptr, &repeated)); QCOMPARE(job.jobId, repeated.jobId); QCOMPARE(jobs.rows.size(), 1);
    QVERIFY(!service.createUploaded(QStringLiteral("operation-other"), Actor, ref, nullptr, &repeated));
    QCOMPARE(jobs.rows.size(), 1); QVERIFY(store->verifyOwnership(ref, authorized()));
    auto forged = ref; forged.ownerActorId = QStringLiteral("other");
    QVERIFY(!service.createUploaded(QStringLiteral("operation-2"), Actor, forged, nullptr, &repeated));
    PackageImportPreflightReport report; const auto id = job.jobId;
    QVERIFY(service.prepare(id, Actor, Key, nullptr, &job, &report));
    QCOMPARE(job.state, PackageJobState::Staged); QCOMPARE(job.rowVersion, quint64(3));
    QCOMPARE(job.artifactSha256, ref.encryptedSha256); QCOMPARE(job.manifestSha256, report.manifestSha256);
    QCOMPARE(job.validationReportSha256, report.validationReportSha256); QCOMPARE(job.stagingReportSha256, report.stagingReportSha256);
    QCOMPARE(job.sourceIdentityDomainId, QStringLiteral("identity-source-1")); QVERIFY(!report.commitEligible);
    QCOMPARE(jobs.transitions, QVector<PackageJobState>({PackageJobState::Validating, PackageJobState::Staged}));
    QVERIFY(provider.calls > 20); QVERIFY(!service.prepare(id, Actor, Key, nullptr, &repeated, &report));
    for (const auto &context : jobs.auditContexts) {
        QCOMPARE(context.sessionId, Actor.sessionId); QCOMPARE(context.authzVersion, Actor.authzVersion);
        QCOMPARE(context.sourceId, QStringLiteral("grant-1")); QVERIFY(identity::audit::validateAuditContext(context));
    }
    provider.permitted = false; QVERIFY(!service.query(id, Actor, &repeated));
}

void TestPackageImportStaging::preparationCancellationCannotOwnIsolationLifecycleOrDeleteCipher() {
    QTemporaryDir temp; const auto root = QDir(temp.path()).filePath(QStringLiteral("private"));
    auto store = PackageImportStaging::open(root, registry()); QVERIFY(store);
    Authorization provider; PackageOperationAuthorization authorization(provider, [] { return Now; }); Jobs jobs;
    PackageImportPreparationService service(QStringLiteral("instance-1"), *store, jobs, authorization);
    QVERIFY(service.reconcileInterrupted());
    auto bytes = capture(temp.path()); QVERIFY(!bytes.isEmpty());
    QBuffer source(&bytes); QVERIFY(source.open(QIODevice::ReadOnly));
    OwnedPackageArtifactRef ref; QVERIFY(service.upload(Actor, source, nullptr, &ref));
    PackageJob prepared; QVERIFY(service.createUploaded(QStringLiteral("isolation-owned"), Actor, ref, nullptr, &prepared));
    PackageImportPreflightReport report;
    QVERIFY(service.prepare(prepared.jobId, Actor, Key, nullptr, &prepared, &report));
    QCOMPARE(prepared.state, PackageJobState::Staged);
    const auto files = QDir(root).entryList(QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot);
    QCOMPARE(files.size(), 2);
    const auto transitions = jobs.transitions;
    const auto auditCount = jobs.auditContexts.size();

    // These inert fake rows represent the independently owned isolation
    // lifecycle. The old preparation service must not signal its cancellation
    // token, change durable state, or remove that service's source ciphertext.
    for (const auto state : {PackageJobState::Isolating, PackageJobState::Isolated}) {
        auto durable = prepared; durable.state = state; ++durable.rowVersion;
        QVERIFY(validatePackageJob(durable)); jobs.rows[0] = durable;
        PackageCancellationToken token; PackageJob output = durable; output.jobId.detach();
        QString error;
        QVERIFY(!service.cancel(output.jobId, Actor, &token, &output, &error));
        QCOMPARE(error, QStringLiteral("PACKAGE_JOB_ISOLATION_SERVICE_REQUIRED"));
        QVERIFY(!token.cancelled()); QVERIFY(output.jobId.isEmpty());
        QCOMPARE(jobs.rows.size(), 1); QCOMPARE(jobs.rows[0].state, state);
        QCOMPARE(jobs.rows[0].rowVersion, durable.rowVersion);
        QCOMPARE(jobs.rows[0].artifactId, ref.artifactId);
        QCOMPARE(jobs.rows[0].artifactSha256, ref.encryptedSha256);
        QCOMPARE(jobs.transitions, transitions); QCOMPARE(jobs.auditContexts.size(), auditCount);
        QCOMPARE(QDir(root).entryList(QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot), files);
        QVERIFY(store->verifyOwnership(ref, authorized()));
    }
}

void TestPackageImportStaging::rejectionCancellationAndInterruptionInvalidateArtifacts() {
    QTemporaryDir temp; const auto root = QDir(temp.path()).filePath(QStringLiteral("private"));
    auto store = PackageImportStaging::open(root, registry()); QVERIFY(store);
    Authorization provider; PackageOperationAuthorization authorization(provider, [] { return Now; }); Jobs jobs;
    auto service = std::make_unique<PackageImportPreparationService>(QStringLiteral("instance-1"), *store, jobs, authorization);
    QVERIFY(service->reconcileInterrupted());
    const auto bytes = capture(temp.path());
    auto create = [&](const QString &operation, PackageJob *job) {
        OwnedPackageArtifactRef ref; return upload(*store, bytes, &ref) && service->createUploaded(operation, Actor, ref, nullptr, job);
    };
    PackageJob job; QVERIFY(create(QStringLiteral("wrong-key"), &job)); auto id = job.jobId;
    PackageImportPreflightReport report; QVERIFY(!service->prepare(id, Actor, QByteArray(32, '\0'), nullptr, &job, &report));
    QCOMPARE(jobs.rows.last().state, PackageJobState::Rejected); QVERIFY(QDir(root).isEmpty());
    QVERIFY(create(QStringLiteral("cancel"), &job)); id = job.jobId; PackageCancellationToken cancellation;
    QVERIFY(service->cancel(id, Actor, &cancellation, &job)); QVERIFY(cancellation.cancelled());
    QCOMPARE(job.state, PackageJobState::Cancelled); QVERIFY(QDir(root).isEmpty());
    QVERIFY(create(QStringLiteral("interrupted"), &job)); id = job.jobId;
    QVERIFY(service->prepare(id, Actor, Key, nullptr, &job, &report));
    service.reset();
    service = std::make_unique<PackageImportPreparationService>(QStringLiteral("instance-1"), *store, jobs, authorization);
    auto reconciled = service->reconcileInterrupted(); QVERIFY(reconciled); QCOMPARE(reconciled.value(), quint64(1));
    QCOMPARE(jobs.rows.last().state, PackageJobState::Interrupted);
    QVERIFY(!service->prepare(id, Actor, Key, nullptr, &job, &report));
    QVERIFY(store->pruneExcept({})); QVERIFY(QDir(root).isEmpty());
    QVERIFY(create(QStringLiteral("late-revocation"), &job)); id = job.jobId;
    jobs.beforeTransition = [&](PackageJobState next) { if (next == PackageJobState::Staged) provider.permitted = false; };
    QVERIFY(!service->prepare(id, Actor, Key, nullptr, &job, &report));
    QCOMPARE(jobs.rows.last().state, PackageJobState::Cancelled); QVERIFY(QDir(root).isEmpty());
    QVERIFY(report.stagingReportSha256.isEmpty());
    provider.permitted = true; jobs.beforeTransition = {};
    QVERIFY(create(QStringLiteral("during-validation-cancel"), &job)); id = job.jobId;
    PackageCancellationToken duringValidation;
    jobs.beforeTransition = [&](PackageJobState next) { if (next == PackageJobState::Validating) duringValidation.cancel(); };
    QVERIFY(!service->prepare(id, Actor, Key, &duringValidation, &job, &report));
    QCOMPARE(jobs.rows.last().state, PackageJobState::Cancelled); QVERIFY(QDir(root).isEmpty());
}

void TestPackageImportStaging::startupPreservesUploadedAndPendingActivationButClearsInterrupted() {
    QTemporaryDir temp; const auto root = QDir(temp.path()).filePath(QStringLiteral("private"));
    auto store = PackageImportStaging::open(root, registry()); QVERIFY(store);
    Authorization provider; PackageOperationAuthorization authorization(provider, [] { return Now; }); Jobs jobs;
    auto service = std::make_unique<PackageImportPreparationService>(QStringLiteral("instance-1"), *store, jobs, authorization);
    PackageJob output; QString error;
    QVERIFY(!service->query(QStringLiteral("unknown"), Actor, &output, &error));
    QCOMPARE(error, QStringLiteral("PACKAGE_PREPARATION_NOT_READY"));
    QVERIFY(service->reconcileInterrupted());
    const auto bytes = capture(temp.path());
    QVector<OwnedPackageArtifactRef> refs;
    for (int index = 0; index != 4; ++index) {
        OwnedPackageArtifactRef ref; QVERIFY(upload(*store, bytes, &ref)); refs.append(ref);
        if (index == 3) continue; // Uploaded but never associated with a job.
        QVERIFY(service->createUploaded(QStringLiteral("startup-%1").arg(index), Actor, ref, nullptr, &output));
        if (index) {
            PackageImportPreflightReport report;
            QVERIFY(service->prepare(output.jobId, Actor, Key, nullptr, &output, &report));
        }
    }
    // An inert fixture for the future independent activation phase; the
    // preparation service itself has no commit or activation method.
    auto &pending = jobs.rows[1];
    pending.state = PackageJobState::PendingActivation; QVERIFY(validatePackageJob(pending));
    service.reset();
    PackageImportPreparationService restarted(QStringLiteral("instance-1"), *store, jobs, authorization);
    const auto result = restarted.reconcileInterrupted(); QVERIFY(result); QCOMPARE(result.value(), quint64(1));
    QCOMPARE(jobs.rows[0].state, PackageJobState::Uploaded);
    QCOMPARE(jobs.rows[1].state, PackageJobState::PendingActivation);
    QCOMPARE(jobs.rows[2].state, PackageJobState::Interrupted);
    QVERIFY(store->verifyOwnership(refs[0], authorized())); QVERIFY(store->verifyOwnership(refs[1], authorized()));
    QVERIFY(!store->verifyOwnership(refs[2], authorized())); QVERIFY(!store->verifyOwnership(refs[3], authorized()));
    QCOMPARE(QDir(root).entryList(QDir::Files).size(), 4);
    QVERIFY(!restarted.reconcileInterrupted()); // No startup cleanup during an active worker lifetime.
    QVERIFY(store->verifyOwnership(refs[0], authorized()));
    QVERIFY(store->remove(refs[0])); QVERIFY(store->remove(refs[1]));
}

void TestPackageImportStaging::startupReadAuditQuotaAndOwnedReferenceFailuresNeverDelete() {
    QTemporaryDir temp; const auto root = QDir(temp.path()).filePath(QStringLiteral("private"));
    auto store = PackageImportStaging::open(root, registry()); QVERIFY(store);
    Authorization provider; PackageOperationAuthorization authorization(provider, [] { return Now; }); Jobs jobs;
    auto service = std::make_unique<PackageImportPreparationService>(QStringLiteral("instance-1"), *store, jobs, authorization);
    QVERIFY(service->reconcileInterrupted());
    const auto bytes = capture(temp.path()); OwnedPackageArtifactRef live, orphan;
    QVERIFY(upload(*store, bytes, &live)); QVERIFY(upload(*store, bytes, &orphan));
    PackageJob job; QVERIFY(service->createUploaded(QStringLiteral("retained"), Actor, live, nullptr, &job));
    service.reset();
    for (int scenario = 0; scenario != 3; ++scenario) {
        jobs.reconcileFails = scenario == 0; jobs.retainedFails = scenario == 1; jobs.forgedRetainedOwner = scenario == 2;
        PackageImportPreparationService restarted(QStringLiteral("instance-1"), *store, jobs, authorization);
        QVERIFY(!restarted.reconcileInterrupted());
        QVERIFY(store->verifyOwnership(live, authorized())); QVERIFY(store->verifyOwnership(orphan, authorized()));
        QCOMPARE(QDir(root).entryList(QDir::Files).size(), 4);
        PackageJob unused; QVERIFY(!restarted.query(job.jobId, Actor, &unused));
    }
    jobs.reconcileFails = jobs.retainedFails = jobs.forgedRetainedOwner = false;
    auto second = job; second.jobId = QStringLiteral("other-job"); second.operationId = QStringLiteral("other-operation");
    second.artifactId = orphan.artifactId; second.artifactSha256 = orphan.encryptedSha256;
    jobs.rows.append(second);
    store.reset(); PackageImportStagingLimits limits; limits.maximumArtifacts = 1;
    store = PackageImportStaging::open(root, registry(), limits); QVERIFY(store);
    PackageImportPreparationService quotaRestart(QStringLiteral("instance-1"), *store, jobs, authorization);
    const auto quota = quotaRestart.reconcileInterrupted(); QVERIFY(!quota);
    QCOMPARE(quota.error().diagnosticCode, QStringLiteral("PACKAGE_LIVE_ARTIFACT_LIMIT"));
    QVERIFY(store->verifyOwnership(live, authorized())); QVERIFY(store->verifyOwnership(orphan, authorized()));
    QCOMPARE(QDir(root).entryList(QDir::Files).size(), 4);
    QVERIFY(store->pruneExcept({live.artifactId, orphan.artifactId}));
    QVERIFY(store->verifyOwnership(live, authorized())); QVERIFY(store->verifyOwnership(orphan, authorized()));
    QVERIFY(store->remove(live)); QVERIFY(store->remove(orphan));
}

void TestPackageImportStaging::authenticatedMalformedManifestRejectsWithStableAuditCode() {
    QTemporaryDir temp; const auto root = QDir(temp.path()).filePath(QStringLiteral("private"));
    auto store = PackageImportStaging::open(root, registry()); QVERIFY(store);
    Authorization provider; PackageOperationAuthorization authorization(provider, [] { return Now; }); Jobs jobs;
    PackageImportPreparationService service(QStringLiteral("instance-1"), *store, jobs, authorization);
    QVERIFY(service.reconcileInterrupted());
    const auto bytes = authenticatedMalformedManifest(capture(temp.path())); QVERIFY(!bytes.isEmpty());
    OwnedPackageArtifactRef ref; QVERIFY(upload(*store, bytes, &ref));
    PackageJob job; QVERIFY(service.createUploaded(QStringLiteral("malformed-manifest"), Actor, ref, nullptr, &job));
    const auto id = job.jobId; PackageImportPreflightReport report; QString error;
    QVERIFY(!service.prepare(id, Actor, Key, nullptr, &job, &report, &error));
    QCOMPARE(error, QStringLiteral("CAPTURE_MANIFEST_DECODE_INVALID"));
    QCOMPARE(jobs.rows.last().state, PackageJobState::Rejected);
    QCOMPARE(jobs.rows.last().rejectionCode, QStringLiteral("CAPTURE_MANIFEST_DECODE_INVALID"));
    QVERIFY(QDir(root).isEmpty()); QVERIFY(report.stagingReportSha256.isEmpty());
    QVERIFY(!jobs.auditContexts.isEmpty());
    QCOMPARE(jobs.auditContexts.last().reasonCode, QStringLiteral("PACKAGE_PREPARATION_STOPPED"));
    QVERIFY(identity::audit::validateAuditContext(jobs.auditContexts.last()));
}

void TestPackageImportStaging::memberIdentifiersCanAliasOutputsAndInvalidIdsStillClearThem() {
    QTemporaryDir temp; auto store = PackageImportStaging::open(QDir(temp.path()).filePath(QStringLiteral("private")), registry()); QVERIFY(store);
    Authorization provider; PackageOperationAuthorization authorization(provider, [] { return Now; }); Jobs jobs;
    jobs.perturbFind = true;
    PackageImportPreparationService service(QStringLiteral("instance-1"), *store, jobs, authorization);
    QVERIFY(service.reconcileInterrupted());
    auto bytes = capture(temp.path()); QBuffer source(&bytes); source.open(QIODevice::ReadOnly);
    OwnedPackageArtifactRef ref; ref.ownerActorId = Actor.subjectId; ref.ownerActorId.detach();
    QVERIFY(store->upload(ref.ownerActorId, source, authorized(), &ref));
    PackageJob job; QVERIFY(service.createUploaded(QStringLiteral("alias-operation"), Actor, ref, nullptr, &job));
    const auto expectedId = job.jobId;
    job.operationId.detach();
    QVERIFY(service.createUploaded(job.operationId, Actor, ref, nullptr, &job)); QCOMPARE(job.jobId, expectedId);
    job.jobId.detach(); QVERIFY(service.query(job.jobId, Actor, &job)); QCOMPARE(job.jobId, expectedId);
    PackageImportPreflightReport report;
    report.validationReportSha256 = Key; report.validationReportSha256.detach();
    job.jobId.detach(); QVERIFY(service.prepare(job.jobId, Actor, QByteArrayView(report.validationReportSha256), nullptr, &job, &report));
    QCOMPARE(job.jobId, expectedId); QCOMPARE(job.state, PackageJobState::Staged);
    // Owned refs nested in a report can likewise be input and output together.
    report.validationReportSha256 = Key; report.validationReportSha256.detach();
    QVERIFY(store->preflight(report.artifact, QByteArrayView(report.validationReportSha256), authorized(), &report));
    QCOMPARE(report.artifact.artifactId, ref.artifactId);
    job.jobId.detach(); QVERIFY(service.query(job.jobId, Actor, &job)); QCOMPARE(job.state, PackageJobState::Staged);
    PackageCancellationToken cancellation;
    job.jobId.detach(); QVERIFY(service.cancel(job.jobId, Actor, &cancellation, &job));
    QCOMPARE(job.jobId, expectedId); QCOMPARE(job.state, PackageJobState::Cancelled);
    for (int action = 0; action != 4; ++action) {
        job.jobId = QString(65, u'x'); job.operationId = QString(65, u'x');
        job.jobId.detach(); job.operationId.detach(); QString error;
        if (action == 0) QVERIFY(!service.query(job.jobId, Actor, &job, &error));
        if (action == 1) QVERIFY(!service.prepare(job.jobId, Actor, Key, nullptr, &job, &report, &error));
        if (action == 2) QVERIFY(!service.cancel(job.jobId, Actor, nullptr, &job, &error));
        if (action == 3) QVERIFY(!service.createUploaded(job.operationId, Actor, ref, nullptr, &job, &error));
        QVERIFY(job.jobId.isEmpty()); QVERIFY(job.operationId.isEmpty());
        QCOMPARE(error, action == 3 ? QStringLiteral("PACKAGE_OPERATION_ID_INVALID") : QStringLiteral("PACKAGE_JOB_ID_INVALID"));
    }
}
QTEST_APPLESS_MAIN(TestPackageImportStaging)
#include "test_package_import_staging.moc"
