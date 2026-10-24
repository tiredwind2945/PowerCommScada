#include "powercommscada/project/PackageRecoveryStoredSourceService.h"
#include "powercommscada/project/ProductionPackageParticipants.h"
#include "powercommscada/project/ProjectPackageCodec.h"
#include "powercommscada/project/EventInputPackageCodec.h"
#include "powercommscada/project/EventInputStreamPackageCodec.h"
#include "powercommscada/project/EventHistorySamplePackageCodec.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QTest>
#include <stdexcept>

using namespace powercommscada;
using namespace project;
using persistence::DbResult;
namespace {
const auto Now = QDateTime::fromString(QStringLiteral("2026-10-20T03:00:00.000Z"), Qt::ISODateWithMs);
const PackageOperationActor Actor{"restore-user", "0a3c3613-e76e-4d02-877c-73b5339aeb3c", 9};
QByteArray sha(QByteArrayView value) { return QCryptographicHash::hash(value, QCryptographicHash::Sha256).toHex(); }
template<class T> DbResult<T> denied() {
    return DbResult<T>::failure({persistence::DbErrorCode::Conflict, "测试拒绝", "TEST_REJECTED", false});
}
class Repository final : public IPackageRecoveryIsolationRepository {
public:
    PackageRecoveryIsolationMutation value;
    QVector<PackageRecoveryEncryptedChunk> packets;
    int mutations = 0, finds = 0;
    std::function<void()> afterVisit;
    QString visitorError;
    DbResult<PackageRecoveryIsolationMutation> begin(const PackageRecoveryIsolationBegin &, const PackageCaptureControl &) override { ++mutations; return denied<PackageRecoveryIsolationMutation>(); }
    DbResult<PackageRecoveryGeneration> append(const PackageRecoveryIsolationAppend &, const PackageCaptureControl &) override { ++mutations; return denied<PackageRecoveryGeneration>(); }
    DbResult<PackageRecoveryIsolationMutation> seal(const PackageRecoveryIsolationSeal &, const PackageCaptureControl &) override { ++mutations; return denied<PackageRecoveryIsolationMutation>(); }
    DbResult<PackageRecoveryIsolationMutation> abort(const PackageRecoveryIsolationAbort &, const PackageCaptureControl *) override { ++mutations; return denied<PackageRecoveryIsolationMutation>(); }
    DbResult<quint64> reconcileInterrupted() override { ++mutations; return denied<quint64>(); }
    DbResult<std::optional<PackageRecoveryIsolationMutation>> findByJob(QStringView id, QStringView actor) override {
        ++finds;
        if (id == value.job.jobId && actor == value.job.actorId) return DbResult<std::optional<PackageRecoveryIsolationMutation>>::success(value);
        return DbResult<std::optional<PackageRecoveryIsolationMutation>>::success(std::nullopt);
    }
    DbResult<quint64> visitChunks(QStringView id, QStringView actor, quint64 version,
        const PackageCaptureControl &control, const PackageRecoveryChunkVisitor &visitor) override {
        if (id != value.generation.generationId || actor != value.job.actorId || version != value.generation.rowVersion) return denied<quint64>();
        const auto snapshot = packets;
        for (const auto &packet : snapshot) { QString error; if (!control.check(&error) || !visitor(packet, &error)) {visitorError=error;return denied<quint64>();} }
        if (afterVisit) afterVisit();
        return DbResult<quint64>::success(snapshot.size());
    }
};
class Grants final : public IInstancePackageAuthorizationProvider {
public:
    bool enabled = true;
    QString grantId = "restore-grant";
    std::function<void()> onRead;
    DbResult<CurrentInstancePackageAuthorization> readCurrent(QStringView instance, const PackageOperationActor &actor) override {
        if (onRead) onRead();
        CurrentPackageSubject subject{actor, PackageSubjectKind::HumanUser, true, true, false, true, Now.addSecs(600)};
        InstanceGrant grant{grantId, instance.toString(), actor.subjectId,
            PackageOperationAuthorization::requiredPermissions(InstancePackageOperation::BackupRestore), actor.authzVersion,
            Now.addSecs(-60), Now.addSecs(600), enabled};
        return DbResult<CurrentInstancePackageAuthorization>::success({instance.toString(), subject, {grant}});
    }
};
class Keys final : public IPackageRecoveryIsolationKeyProvider {
public:
    PackageRecoveryIsolationKey value{{"restore-instance", "target-deployment", "target-domain"}, "target:key", "version-1", QByteArray(32, 'k')};
    int reads = 0;
    std::function<void()> onRead;
    DbResult<PackageRecoveryIsolationKey> readCurrent(const PackageRecoveryTargetBinding &) override {
        ++reads; if (onRead) onRead();
        return DbResult<PackageRecoveryIsolationKey>::success(value);
    }
};
class Target final : public IPackageRecoveryTargetRepository {
public:
    PackageRecoveryTargetSnapshot value;
    std::function<void()> onRead;
    DbResult<PackageRecoveryTargetSnapshot> capture(const PackageCaptureControl &control, const PackageRecoveryCatalogLimits &) override {
        if (onRead) onRead();
        QString error; if (!control.check(&error)) return denied<PackageRecoveryTargetSnapshot>();
        return DbResult<PackageRecoveryTargetSnapshot>::success(value);
    }
};
struct Fixture {
    Repository repository; Grants grants; Keys keys; Target target;
    UnresolvedPackageRecoveryDependencies dependencies;
    QDateTime now = Now;
    PackageOperationAuthorization authorization{grants, [this] { return now; }};
    PackageRecoveryStoredSourceService service{"restore-instance", repository, target, dependencies, keys, authorization,
        {}, 30000, [this] { return now; }};
    PackageParticipantRegistry registry;
    PackageManifest manifest;
    PackageRecoveryCatalog catalog;
    QByteArray payload;
    QString error;
    bool valid = false;
    Fixture(bool empty = false, bool extraSecret = false, quint32 sourceVersion = 34) {
        if (!registerProductionPackageParticipants(&registry, &error)) return;
        PackageRecoveryCatalogProjector source(registry), destination(registry);
        payload = empty ? QByteArray{} : ProjectPackageCodec::encode({"restored-project", "Source project", ProjectStatus::PendingActivation, {}, 1, Now, Now});
        if (!empty && !source.appendValidatedRecord(u"project.metadata", payload, &error)) return;
        if (!source.finish(sourceVersion, true, &catalog, &error) || !destination.finish(36, false, &target.value.catalog, &error)) return;
        target.value.binding = keys.value.target; target.value.capturedAtUtc = Now;
        if (!sealPackageRecoveryTargetSnapshot(&target.value, &error)) return;
        manifest.formatVersion = 2; manifest.scope = PackageScope::Instance; manifest.packageType = PackageCoverage::FullBackup;
        manifest.packageId = "stored-package"; manifest.producerVersion = "stored-source-test";
        manifest.sourceDeploymentId = "source-deployment"; manifest.sourceIdentityDomainId = "source-domain";
        manifest.sourceSchemaVersion = sourceVersion; manifest.exportBoundaryUtc = Now; manifest.security = {true, "AES-256-GCM", "source:key"};
        manifest.identitySnapshot = {0, 0, 0, sha({}), sha({})};
        if (!empty) manifest.projects.append({"restored-project", {}, 1, {}, sha(payload + '\n')});
        if (extraSecret) manifest.externalSecretRefs.append("future:dependency");
        for (const auto &d : registry.descriptors())
            if (d.introducedSourceSchemaVersion <= sourceVersion) manifest.modules.append({d.participantId, productionPackageParticipantSchemaVersion(d,manifest.sourceSchemaVersion), true});
        for (const auto &p : catalog.participants) {
            manifest.entries.append({"records/" + p.participantId + ".ndjson", p.participantId, p.recordCount, p.bytes, p.contentSha256});
            manifest.watermarks.append({p.participantId, {}, {}, {}, 0, p.recordCount, p.contentSha256});
        }
        if (!finalizePackageRecoverySourceCatalog(manifest, registry, {}, &catalog, &error)) return;
        auto &m = repository.value; auto &g = m.generation; auto &j = m.job;
        j = {"restore-job", "restore-operation", Actor.subjectId, "0123456789abcdef0123456789abcdef", sha("source"), "source-domain",
            sha(PackageManifestCodec::encode(manifest)), sha("validation"), sha("staging"), {}, PackageJobState::Isolated, 6, Now, Now};
        g.generationId = "stored-generation"; g.jobId = j.jobId; g.ownerActorId = j.actorId;
        g.source = {manifest.packageId, manifest.sourceDeploymentId, manifest.sourceIdentityDomainId, sourceVersion,
            j.artifactSha256, j.manifestSha256, j.validationReportSha256, j.stagingReportSha256, catalog.catalogSha256};
        // A generation sealed against schema34 retains its original AAD even
        // after the current target has migrated to36.
        g.target = {target.value.binding, sourceVersion,
            target.value.inventorySha256, target.value.configurationSha256, target.value.identitySha256, target.value.authzVectorSha256};
        g.targetKeyReference = keys.value.reference; g.targetKeyVersion = keys.value.versionId;
        g.planSha256 = sha("original-plan"); g.sourceManifest = PackageManifestCodec::encode(manifest);
        g.blockers = {"RECOVERY_SQL_COMMIT_UNIMPLEMENTED"}; g.expectedRecords = empty ? 0 : 1; g.expectedPayloadBytes = payload.size();
        g.rowVersion = 1; g.createdAtUtc = g.updatedAtUtc = Now;
        if (!empty) {
            PackageRecoveryEncryptedChunk packet;
            if (!PackageRecoveryChunkCipher::encrypt(g, 1, u"project.metadata", payload.size(), sha(payload), 1, 1, payload, keys.value.key, &packet, &error)) return;
            repository.packets.append(packet);
        }
        g.state = PackageRecoveryGenerationState::Sealed;
        g.writtenRecords = g.expectedRecords; g.writtenPayloadBytes = g.expectedPayloadBytes;
        g.writtenChunks = repository.packets.size(); g.storedCiphertextBytes = g.writtenPayloadBytes + 28 * g.writtenChunks;
        rehashPackets(); valid = validatePackageRecoveryGeneration(g, &error) && validatePackageJob(j);
    }
    void rehashPackets() {
        QCryptographicHash hash(QCryptographicHash::Sha256);
        for (const auto &p : repository.packets) { hash.addData(PackageRecoveryGenerationPackageCodec::encodeChunk(p)); hash.addData(QByteArrayView("\n", 1)); }
        repository.value.generation.encryptedChunksSha256 = hash.result().toHex();
    }
};
}
class StoredSourceTest final : public QObject {
    Q_OBJECT
private slots:
    void selectedProjectValuesAppearOnlyAfterCompletePlanRecheck(){
        Fixture f;QVERIFY2(f.valid,qPrintable(f.error));QString error;PackageRecoveryStoredPlan plan;
        QVERIFY2(f.service.createPlan(u"restore-job",Actor,nullptr,&plan,&error),qPrintable(error));
        PackageRecoveryProjectRecords records;PackageRecoveryCommitCheck checked;
        QVERIFY2(f.service.checkProjectRecordsBeforeCommit(plan,Actor,nullptr,&checked,&records,&error),qPrintable(error));
        QCOMPARE(records.projects.size(),1);QVERIFY(records.revisions.isEmpty());
        QCOMPARE(records.projects[0].value.projectId,QStringLiteral("restored-project"));
        QCOMPARE(records.projects[0].sourceSha256,f.catalog.entities[0].contentSha256);
        records.controlCommands.append({{},QByteArray("stale command envelope")});
        records.controlOperations.append({{},QByteArray("stale receipt envelope")});
        f.repository.afterVisit=[&]{++f.repository.value.job.rowVersion;};
        QVERIFY(!f.service.checkProjectRecordsBeforeCommit(plan,Actor,nullptr,&checked,&records,&error));
        QVERIFY(records.projects.isEmpty()&&records.revisions.isEmpty()&&records.controlCommands.isEmpty()&&records.controlOperations.isEmpty());QVERIFY(!checked.evidenceCurrent);
        QCOMPARE(f.repository.mutations,0);
    }
    void selectedValuesShareTheSourceMetadataBudget(){
        Fixture f;QVERIFY(f.valid);QString error;PackageRecoveryStoredPlan plan;
        QVERIFY(f.service.createPlan(u"restore-job",Actor,nullptr,&plan,&error));
        PackageRecoveryCatalogLimits limits;limits.maximumMetadataBytes=1024;
        PackageRecoveryStoredSourceService bounded("restore-instance",f.repository,f.target,f.dependencies,f.keys,f.authorization,limits,30000,[&]{return f.now;});
        PackageRecoveryProjectRecords records;PackageRecoveryCommitCheck checked;
        QVERIFY(!bounded.checkProjectRecordsBeforeCommit(plan,Actor,nullptr,&checked,&records,&error));
        QCOMPARE(f.repository.visitorError,QStringLiteral("RECOVERY_PROJECT_RECORD_LIMIT"));
        QVERIFY(records.projects.isEmpty()&&records.revisions.isEmpty()&&records.controlCommands.isEmpty()&&records.controlOperations.isEmpty());QVERIFY(!checked.evidenceCurrent);
    }
    void authenticatedLegacySealCannotBypassNewCrossRecordValidation() {
        Fixture f;QVERIFY2(f.valid,qPrintable(f.error));
        QJsonObject event{{"eventId","event-a"},{"eventKind","pointTransition"},{"pointId","historical-point"},
            {"bindingId","historical-binding"},{"channelId","historical-channel"},{"sourceGeneration","3"},
            {"sequence","1"},{"sourceEventId",QJsonValue::Null},{"sourceSequence",QJsonValue::Null},
            {"effectiveConfigRevision","historical-revision"},{"origin","replay"},
            {"value",QJsonObject{{"kind","singlePoint"},{"value",true}}},
            {"quality",QJsonObject{{"validity","good"},{"freshness","fresh"},{"test",false},{"substituted",false},{"raw",QJsonValue::Null}}},
            {"sourceTime",QJsonObject{{"seconds","100"},{"nanos",0},{"precision","second"},{"trust","untrusted"}}},
            {"receivedTime",QJsonObject{{"seconds","101"},{"nanos",123}}}};
        auto changed=event;changed["value"]=QJsonObject{{"kind","singlePoint"},{"value",false}};
        const QVector<QPair<QString,QByteArray>> records{
            {"project.metadata",f.payload},
            {"event.inputs",EventInputPackageCodec::encode({"restored-project","node-a","stream-a",QJsonArray{event}})},
            {"event.inputStreamCheckpoints",EventInputStreamPackageCodec::encode({"restored-project","node-a","stream-a",2,"checkpoint-a"})},
            {"history.eventSamples",EventHistorySamplePackageCodec::encode({{"restored-project","node-a","stream-a"},changed})}};
        // Model an old sealed catalog that certified reference closure without
        // the cross-record join. Authenticate every new byte and summary, so
        // rejection must come from the reader's current relational validation.
        PackageRecoveryCatalogProjector historical(f.registry);QString error;
        for(const auto &[id,bytes]:records){QVERIFY2(!bytes.isEmpty(),qPrintable(id));QVERIFY2(historical.appendValidatedRecord(id,bytes,&error),qPrintable(error));}
        QVERIFY(historical.finish(34,false,&f.catalog,&error));f.catalog.configurationReferencesVerified=true;
        QVERIFY(sealPackageRecoveryCatalog(&f.catalog,&error));f.manifest.entries.clear();f.manifest.watermarks.clear();
        for(const auto &p:f.catalog.participants){
            f.manifest.entries.append({"records/"+p.participantId+".ndjson",p.participantId,p.recordCount,p.bytes,p.contentSha256});
            f.manifest.watermarks.append({p.participantId,{},{},{},0,p.recordCount,p.contentSha256});
        }
        QVERIFY2(finalizePackageRecoverySourceCatalog(f.manifest,f.registry,{},&f.catalog,&error),qPrintable(error));
        auto &g=f.repository.value.generation;auto &job=f.repository.value.job;
        g.sourceManifest=PackageManifestCodec::encode(f.manifest);job.manifestSha256=sha(g.sourceManifest);
        g.source.manifestSha256=job.manifestSha256;g.source.catalogSha256=f.catalog.catalogSha256;
        g.expectedRecords=quint64(records.size());g.expectedPayloadBytes=0;
        for(const auto &record:records)g.expectedPayloadBytes+=quint64(record.second.size());
        g.state=PackageRecoveryGenerationState::Writing;g.writtenRecords=g.writtenPayloadBytes=g.writtenChunks=g.storedCiphertextBytes=0;
        g.encryptedChunksSha256.clear();f.repository.packets.clear();quint64 ordinal=0;
        for(const auto &[id,bytes]:records){
            PackageRecoveryEncryptedChunk chunk;
            QVERIFY2(PackageRecoveryChunkCipher::encrypt(g,++ordinal,id,bytes.size(),sha(bytes),1,1,bytes,f.keys.value.key,&chunk,&error),qPrintable(error));
            f.repository.packets.append(chunk);
        }
        g.state=PackageRecoveryGenerationState::Sealed;g.writtenRecords=g.expectedRecords;g.writtenPayloadBytes=g.expectedPayloadBytes;
        g.writtenChunks=quint64(records.size());g.storedCiphertextBytes=g.writtenPayloadBytes+28*g.writtenChunks;f.rehashPackets();
        QVERIFY2(validatePackageRecoveryGeneration(g,&error),qPrintable(error));QVERIFY(validatePackageJob(job));
        PackageRecoveryStoredSource source;
        QVERIFY(!f.service.analyse(u"restore-job",Actor,nullptr,&source,&error));
        QCOMPARE(error,QStringLiteral("RECOVERY_EVENT_SOURCE_CONTENT_MISMATCH"));QVERIFY(source.catalog.entities.isEmpty());QVERIFY(source.job.jobId.isEmpty());
        QCOMPARE(f.repository.mutations,0);QCOMPARE(g.state,PackageRecoveryGenerationState::Sealed);
        PackageRecoveryStoredPlan plan;QVERIFY(!f.service.createPlan(u"restore-job",Actor,nullptr,&plan,&error));
        QVERIFY(plan.plan.planSha256.isEmpty());QVERIFY(!plan.plan.executionEligible&&!plan.plan.activationEligible);
    }
    void completeSourceReplansWithoutUploadsOrMutations() {
        Fixture f; QVERIFY2(f.valid, qPrintable(f.error)); QString error; PackageRecoveryStoredSource source;
        QVERIFY2(f.service.analyse(u"restore-job", Actor, nullptr, &source, &error), qPrintable(error));
        QCOMPARE(source.catalog.catalogSha256, f.catalog.catalogSha256); QCOMPARE(source.catalog.participants.size(), 35);
        PackageRecoveryStoredPlan plan; QVERIFY2(f.service.createPlan(u"restore-job", Actor, nullptr, &plan, &error), qPrintable(error));
        QVERIFY(!plan.plan.executionEligible && !plan.plan.activationEligible);
        QVERIFY(plan.plan.blockers.contains("RECOVERY_SQL_COMMIT_UNIMPLEMENTED"));
        PackageRecoveryCommitCheck check; QVERIFY2(f.service.checkBeforeCommit(plan, Actor, nullptr, &check, &error), qPrintable(error));
        QVERIFY(check.evidenceCurrent && !check.executionEligible && !check.activationEligible);
        QCOMPARE(f.repository.mutations, 0); QCOMPARE(f.repository.value.job.state, PackageJobState::Isolated);
        auto staged = f.repository.value.job; const PackageOperationAuthorizationReceipt grant{"restore-instance", Actor.subjectId, "restore-grant", Actor.authzVersion, InstancePackageOperation::BackupRestore, PackageAuthorizationStage::Validate, Now};
        PackageRecoveryPlan invalid; QVERIFY(!buildPackageRecoveryPlan(staged, plan.plan.source, f.catalog, f.target.value, plan.plan.dependencies, Actor, grant, Now, &invalid));
    }
    void emptyInstanceAndAdditionalDeclaredSecretsRetainBoundaries() {
        for (const auto version : {quint32(34), quint32(35), quint32(36)}) for (bool empty : {false, true}) {
            Fixture f(empty, true, version); QVERIFY2(f.valid, qPrintable(f.error)); PackageRecoveryStoredSource result; QString error;
            QVERIFY2(f.service.analyse(u"restore-job", Actor, nullptr, &result, &error), qPrintable(error));
            QCOMPARE(result.catalog.externalSecretRefs, QStringList{"future:dependency"});
            QCOMPARE(result.catalog.catalogSha256, f.catalog.catalogSha256);
            QCOMPARE(result.catalog.sourceSchemaVersion,version);
            QCOMPARE(result.catalog.participants.size(),version>=36?36:35);
        }
    }
    void ciphertextOrderAndMissingPacketsRejectWithoutPartialMetadata() {
        for (int variant = 0; variant < 4; ++variant) {
            Fixture f; QVERIFY(f.valid);
            if (variant == 0) f.repository.packets[0].tag[0] ^= 1;
            if (variant == 1) f.repository.packets[0].recordOrdinal = 2;
            if (variant == 2) f.repository.packets.clear();
            if (variant == 3) f.repository.value.generation.encryptedChunksSha256 = sha("wrong-seal");
            PackageRecoveryStoredSource out; out.job.jobId = "old-result"; QString error;
            QVERIFY(!f.service.analyse(u"restore-job", Actor, nullptr, &out, &error)); QVERIFY(out.job.jobId.isEmpty());
        }
    }
    void ownerLifecycleTargetAndProviderExceptionsFailClosed() {
        for (int variant = 0; variant < 5; ++variant) {
            Fixture f; QVERIFY(f.valid); auto actor = Actor;
            if (variant == 0) actor.subjectId = "Restore-user";
            if (variant == 1) f.repository.value.job.state = PackageJobState::Staged;
            if (variant == 2) { f.target.value.binding.deploymentId = "other-target"; QVERIFY(sealPackageRecoveryTargetSnapshot(&f.target.value)); }
            if (variant == 3) f.keys.onRead = [] { throw std::runtime_error("provider"); };
            if (variant == 4) f.keys.value.versionId = "other-version";
            PackageRecoveryStoredSource out; QString error;
            QVERIFY(!f.service.analyse(u"restore-job", actor, nullptr, &out, &error)); QVERIFY(out.generation.generationId.isEmpty());
        }
    }
    void rotationWithSameKeyVersionAndLateRevocationReject() {
        for (int variant = 0; variant < 4; ++variant) {
            Fixture f; QVERIFY(f.valid); PackageCancellationToken token;
            f.repository.afterVisit = [&] {
                if (variant == 0) f.keys.value.key[0] ^= 1;
                if (variant == 1) f.grants.enabled = false;
                if (variant == 2) ++f.repository.value.generation.rowVersion;
                if (variant == 3) token.cancel();
            };
            PackageRecoveryStoredSource out; QString error;
            QVERIFY(!f.service.analyse(u"restore-job", Actor, &token, &out, &error)); QVERIFY(out.manifest.packageId.isEmpty());
        }
        Fixture f; QVERIFY(f.valid);
        f.keys.onRead = [&] { if (f.repository.finds >= 2) f.grants.enabled = false; };
        PackageRecoveryStoredSource out; QString error;
        QVERIFY(!f.service.analyse(u"restore-job", Actor, nullptr, &out, &error)); QVERIFY(out.catalog.catalogSha256.isEmpty());
    }
    void manifestParticipantSummariesAndCatalogCannotBeSubstituted() {
        Fixture f; QVERIFY(f.valid); auto bad = f.catalog;
        for (auto &p : bad.participants) if (p.recordCount) p.contentSha256 = sha("substituted-participant");
        QVERIFY(sealPackageRecoveryCatalog(&bad));
        QVERIFY(!finalizePackageRecoverySourceCatalog(f.manifest, f.registry, {}, &bad));
        bad = f.catalog; bad.participants.removeLast(); QVERIFY(sealPackageRecoveryCatalog(&bad));
        QVERIFY(!finalizePackageRecoverySourceCatalog(f.manifest, f.registry, {}, &bad));
        f.repository.value.generation.sourceManifest.append(' ');
        PackageRecoveryStoredSource out; QString error; QVERIFY(!f.service.analyse(u"restore-job", Actor, nullptr, &out, &error));
    }
    void planRecheckRejectsChangedGenerationTargetGrantExpiryAndKey() {
        for (int variant = 0; variant < 6; ++variant) {
            Fixture f; QVERIFY(f.valid); PackageRecoveryStoredPlan plan; QString error;
            QVERIFY2(f.service.createPlan(u"restore-job", Actor, nullptr, &plan, &error), qPrintable(error));
            if (variant == 0) ++plan.generationRowVersion;
            if (variant == 1) { f.target.value.binding.identityDomainId = "changed-domain"; QVERIFY(sealPackageRecoveryTargetSnapshot(&f.target.value)); }
            if (variant == 2) f.grants.grantId = "new-grant";
            if (variant == 3) f.now = Now.addSecs(120);
            if (variant == 4) f.repository.packets[0].ciphertext[0] ^= 1;
            if (variant == 5) { f.repository.finds = 0; f.grants.onRead = [&] { if (f.repository.finds >= 2) f.keys.value.key[0] = 'x'; }; }
            PackageRecoveryCommitCheck out; out.evidenceCurrent = true;
            QVERIFY(!f.service.checkBeforeCommit(plan, Actor, nullptr, &out, &error)); QVERIFY(!out.evidenceCurrent);
        }
    }
    void outputAliasingAndOversizedInputsAreSafe() {
        Fixture f; QVERIFY(f.valid); PackageRecoveryStoredSource source; QString error;
        QVERIFY(f.service.analyse(u"restore-job", Actor, nullptr, &source, &error));
        QVERIFY(f.service.analyse(source.job.jobId, Actor, nullptr, &source, &error));
        PackageRecoveryStoredPlan plan; QVERIFY(f.service.createPlan(u"restore-job", Actor, nullptr, &plan, &error));
        QVERIFY(f.service.createPlan(plan.plan.jobId, plan.plan.actor, nullptr, &plan, &error));
        QVERIFY(!f.service.analyse(QString(100000, 'x'), Actor, nullptr, &source, &error)); QVERIFY(source.job.jobId.isEmpty());
    }
    void slowFinalAuthorizationCannotReturnPastTheCallBudget() {
        Fixture f; QVERIFY(f.valid); int finalReads = 0; bool delayed = false;
        f.grants.onRead = [&] {
            if (f.repository.finds >= 2 && ++finalReads == 5) { delayed = true; QTest::qSleep(60); }
        };
        PackageRecoveryStoredSourceService bounded("restore-instance", f.repository, f.target, f.dependencies,
            f.keys, f.authorization, {}, 50, [&] { return f.now; });
        PackageRecoveryStoredSource out; QString error;
        QVERIFY(!bounded.analyse(u"restore-job", Actor, nullptr, &out, &error));
        QVERIFY(delayed); QVERIFY(out.catalog.catalogSha256.isEmpty());
        QCOMPARE(error, QStringLiteral("RECOVERY_STORED_DEADLINE_OR_CANCELLED"));
    }
};
QTEST_GUILESS_MAIN(StoredSourceTest)
#include "test_package_recovery_stored_source.moc"
