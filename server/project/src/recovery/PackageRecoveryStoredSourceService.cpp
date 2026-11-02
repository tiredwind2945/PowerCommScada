#include "powercommscada/project/PackageRecoveryStoredSourceService.h"
#include "powercommscada/project/ChannelPackageCodec.h"
#include "powercommscada/project/LogicalPointPackageCodec.h"
#include "powercommscada/project/EquipmentDirectoryPackageCodec.h"
#include "powercommscada/project/EquipmentScopePackageCodec.h"
#include "powercommscada/project/ScreenScenePackageCodec.h"
#include "powercommscada/project/EngineeringSetupPackageCodec.h"
#include "powercommscada/project/ForwardingConfigurationPackageCodec.h"
#include "powercommscada/project/AlarmRulePackageCodec.h"
#include "powercommscada/project/ControlPackageCodec.h"
#include "powercommscada/project/IdentityAdministrationPackageCodec.h"
#include "powercommscada/project/ProductionPackageParticipants.h"
#include "powercommscada/project/ProjectPackageCodec.h"
#include "powercommscada/project/ProjectRevisionPackageCodec.h"
#include "../package/PackageSensitiveKeyPrivate.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <openssl/crypto.h>

namespace powercommscada::project {
namespace {
bool fail(QString *error, const char *code) {
    if (error) *error = QString::fromLatin1(code);
    return false;
}
template<class T> bool failed(const persistence::DbResult<T> &result, QString *error) {
    if (error) *error = result.error().diagnosticCode.isEmpty()
        ? QStringLiteral("RECOVERY_STORED_REPOSITORY_FAILED") : result.error().diagnosticCode;
    return false;
}
struct WipeBytes {
    QByteArray &bytes;
    ~WipeBytes() { if (!bytes.isEmpty()) OPENSSL_cleanse(bytes.data(), bytes.size()); }
};
bool identifier(QStringView value) {
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._:-]{0,63}\\z"));
    return value.size() <= 64 && pattern.matchView(value).hasMatch();
}
bool sameBinding(const PackageRecoveryTargetBinding &a, const PackageRecoveryTargetBinding &b) {
    return a.instanceId == b.instanceId && a.deploymentId == b.deploymentId && a.identityDomainId == b.identityDomainId;
}
bool sameActor(const PackageOperationActor &a, const PackageOperationActor &b) {
    return a.subjectId == b.subjectId && a.sessionId == b.sessionId && a.authzVersion == b.authzVersion;
}
bool ownedSealed(const PackageRecoveryIsolationMutation &m, QStringView jobId,
    const PackageOperationActor &actor, QStringView instanceId) {
    const auto &g = m.generation; const auto &j = m.job; const auto &s = g.source;
    return validatePackageRecoveryGeneration(g) && validatePackageJob(j)
        && g.state == PackageRecoveryGenerationState::Sealed && j.state == PackageJobState::Isolated
        && g.jobId == jobId && j.jobId == jobId && g.ownerActorId == actor.subjectId && j.actorId == actor.subjectId
        && g.target.binding.instanceId == instanceId && s.encryptedSha256 == j.artifactSha256
        && s.identityDomainId == j.sourceIdentityDomainId && s.manifestSha256 == j.manifestSha256
        && s.validationReportSha256 == j.validationReportSha256 && s.stagingReportSha256 == j.stagingReportSha256;
}
bool sameStored(const PackageRecoveryIsolationMutation &a, const PackageRecoveryIsolationMutation &b) {
    const auto &x = a.job; const auto &y = b.job;
    return x.jobId == y.jobId && x.operationId == y.operationId && x.actorId == y.actorId
        && x.artifactId == y.artifactId && x.artifactSha256 == y.artifactSha256
        && x.sourceIdentityDomainId == y.sourceIdentityDomainId && x.manifestSha256 == y.manifestSha256
        && x.validationReportSha256 == y.validationReportSha256 && x.stagingReportSha256 == y.stagingReportSha256
        && x.rejectionCode == y.rejectionCode && x.state == y.state && x.rowVersion == y.rowVersion
        && x.createdAtUtc == y.createdAtUtc && x.updatedAtUtc == y.updatedAtUtc
        && PackageRecoveryGenerationPackageCodec::encodeGeneration(a.generation)
            == PackageRecoveryGenerationPackageCodec::encodeGeneration(b.generation);
}
bool sameTarget(const PackageRecoveryTargetEvidence &a, const PackageRecoveryTargetEvidence &b) {
    // Appended history/audit changes inventory, but cannot silently change the
    // configuration, IAM or authorization claims of a checked plan.
    return sameBinding(a.binding, b.binding) && a.schemaVersion == b.schemaVersion
        && a.configurationSha256 == b.configurationSha256 && a.identitySha256 == b.identitySha256
        && a.authzVectorSha256 == b.authzVectorSha256;
}
QByteArray decisions(const PackageRecoveryPlan &plan) {
    return QJsonDocument(QJsonDocument::fromJson(encodePackageRecoveryPlan(plan)).object()
        .value(QStringLiteral("decisions")).toArray()).toJson(QJsonDocument::Compact);
}
bool sameSource(const PackageRecoverySourceEvidence &a, const PackageRecoverySourceEvidence &b) {
    return a.artifactId == b.artifactId && a.packageId == b.packageId && a.deploymentId == b.deploymentId
        && a.identityDomainId == b.identityDomainId && a.schemaVersion == b.schemaVersion
        && a.encryptedSha256 == b.encryptedSha256 && a.manifestSha256 == b.manifestSha256
        && a.validationReportSha256 == b.validationReportSha256 && a.stagingReportSha256 == b.stagingReportSha256
        && a.catalogSha256 == b.catalogSha256;
}
bool collectProjectRecord(QStringView participant,QByteArrayView bytes,const PackageRecoveryCatalogLimits &limits,
    PackageRecoveryProjectRecords &records,quint64 &charged,QString *error){
    if(participant!=u"project.metadata"&&participant!=u"project.revisions"
        &&participant!=u"project.channels"&&participant!=u"project.logicalPoints"
        &&participant!=u"equipment.pointAssignments"&&participant!=u"equipment.directory"&&participant!=u"screens.scenes"
        &&participant!=u"project.engineeringSetups"&&participant!=u"project.forwardingConfiguration"
        &&participant!=u"control.commands"&&participant!=u"control.targetOperations"&&participant!=u"control.recovery"
        &&participant!=u"alarm.rules"&&participant!=u"control.targets"&&participant!=u"identity.systemSubjects")return true;
    const quint64 cost=quint64(bytes.size())*3+1024;
    if(cost>limits.maximumMetadataBytes-charged
        ||quint64(records.projects.size()+records.revisions.size()+records.channels.size()+records.points.size()
            +records.equipment.size()+records.pointAssignments.size()+records.screens.size()+records.engineering.size()+records.forwarding.size()+records.alarmRules.size()
            +records.controlTargets.size()+records.controlCommands.size()+records.controlRecovery.size()+records.controlOperations.size()+records.systemSubjectEvidence.size())>=limits.maximumEntities)
        return fail(error,"RECOVERY_PROJECT_RECORD_LIMIT");
    const auto object=QJsonDocument::fromJson(bytes.toByteArray()).object();
    const auto kind=participant==u"project.metadata"?u"project":participant==u"project.revisions"?u"revision":
        participant==u"project.channels"?u"channel":participant==u"project.logicalPoints"?u"logical_point":
        participant==u"equipment.pointAssignments"?u"point_assignment_set":participant==u"equipment.directory"?u"equipment_directory":participant==u"screens.scenes"?u"screen":
        participant==u"project.engineeringSetups"?u"engineering_setup":participant==u"alarm.rules"?u"alarm_rule":
        participant==u"control.commands"?u"control_command":participant==u"control.recovery"?u"control_recovery":participant==u"control.targetOperations"?u"control_target_operation":
        participant==u"control.targets"?u"control_target_set":participant==u"identity.systemSubjects"?u"system_subject":u"forwarding_configuration";
    const auto sha=packageRecoveryEntityContentSha256(kind,participant==u"control.targets"?object["record"].toObject():object);
    if(participant==u"project.metadata"){
        static const QSet<QString> keys{"recordType","schemaVersion","projectId","name","status","activeRevisionId","rowVersion","createdAt","updatedAt"};
        for(auto i=object.begin();i!=object.end();++i)if(!keys.contains(i.key()))return fail(error,"RECOVERY_PROJECT_UNKNOWN_FIELD");
        Project value;if(!ProjectPackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,{},&value,error))return false;
        records.projects.append({std::move(value),sha});
    }else if(participant==u"project.revisions"){
        ProjectRevision value;if(!ProjectRevisionPackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,{},&value,error))return false;
        const bool removed=!value.forwardRuntimeModelJson.isEmpty();
        value.forwardRuntimeModelJson.clear();value.forwardRuntimeModelSha256.clear();value.forwardRuntimeSourceRowVersion=0;
        records.revisions.append({std::move(value),sha,packageRecoveryEntityContentSha256(u"revision_number",object),removed});
    }else if(participant==u"project.channels"){
        Channel value;if(!ChannelPackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,{},&value,error))return false;
        records.channels.append({std::move(value),sha});
    }else if(participant==u"project.logicalPoints"){
        LogicalPoint value;if(!LogicalPointPackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,{},&value,error))return false;
        QVector<QByteArray> bindings;
        for(const auto &input:object["iec104Inputs"].toArray())
            bindings.append(packageRecoveryEntityContentSha256(u"source_binding",input.toObject()));
        records.points.append({std::move(value),sha,std::move(bindings)});
    }else if(participant==u"equipment.pointAssignments"){
        equipment::PointAssignmentRecord value;if(!PointAssignmentPackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,{},&value,error))return false;records.pointAssignments.append({std::move(value),sha});
    }else if(participant==u"equipment.directory"){
        equipment::EquipmentDirectoryRecord value;if(!EquipmentDirectoryPackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,{},&value,error))return false;
        records.equipment.append({std::move(value),sha});
    }else if(participant==u"screens.scenes"){
        screens::ScreenSceneRecord value;if(!ScreenScenePackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,{},&value,error))return false;
        records.screens.append({std::move(value),sha});
    }else if(participant==u"project.engineeringSetups"){
        EngineeringSetupRecord value;if(!EngineeringSetupPackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,{},&value,error))return false;
        records.engineering.append({std::move(value),sha});
    }else if(participant==u"alarm.rules"){
        alarm::AlarmRuleRecord value;if(!AlarmRulePackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,{},&value,error))return false;
        records.alarmRules.append({std::move(value),sha});
    }else if(participant==u"control.targets"){
        control::ControlTargetSet value;if(!ControlTargetPackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,{},&value,error))return false;
        records.controlTargets.append({std::move(value),sha});
    }else if(participant==u"control.commands"){
        std::optional<control::ControlCommand> value;
        if(!ControlCommandPackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,&value,error)||!value)return false;
        records.controlCommands.append({std::move(*value),bytes.toByteArray()});
    }else if(participant==u"control.recovery"){
        std::optional<control::ControlRecoveryRecord> value;
        if(!ControlRecoveryPackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,&value,error)||!value)return false;
        records.controlRecovery.append({std::move(*value),bytes.toByteArray()});
    }else if(participant==u"control.targetOperations"){
        std::optional<ControlTargetOperationRecord> value;
        if(!ControlTargetOperationPackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,&value,error)||!value)return false;
        records.controlOperations.append({std::move(*value),bytes.toByteArray()});
    }else if(participant==u"identity.systemSubjects"){
        identity::SystemSubject value;if(!SystemSubjectPackageCodec::decode(bytes,SystemSubjectPackageImportMode::SameIdentityDomainBackupRestore,{},&value,error))return false;
        records.systemSubjectEvidence.append({std::move(value),sha});
    }else{
        ForwardingConfigurationRecord value;if(!ForwardingConfigurationPackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,{},&value,error))return false;
        records.forwarding.append({std::move(value),sha});
    }
    charged+=cost;return true;
}
}

PackageRecoveryStoredSourceService::PackageRecoveryStoredSourceService(QString instanceId,
    IPackageRecoveryIsolationRepository &repository, IPackageRecoveryTargetRepository &target,
    IPackageRecoveryDependencyProvider &dependencies, IPackageRecoveryIsolationKeyProvider &keys,
    PackageOperationAuthorization &authorization, PackageRecoveryCatalogLimits limits,
    qint64 maximumDurationMs, Clock clock)
    : m_instanceId(std::move(instanceId)), m_repository(repository), m_target(target), m_dependencies(dependencies),
      m_keys(keys), m_authorization(authorization), m_limits(limits), m_maximumDurationMs(maximumDurationMs),
      m_clock(clock ? std::move(clock) : Clock([] { return QDateTime::currentDateTimeUtc(); })) {}

bool PackageRecoveryStoredSourceService::derive(QStringView inputId, const PackageOperationActor &inputActor,
    const PackageCancellationToken *token, PackageRecoveryStoredSource *out,
    PackageRecoveryStoredPlan *outPlan, QString *error, PackageAuthorizationStage finalStage,
    PackageRecoveryProjectRecords *outRecords) {
    const auto id = inputId.size() <= 64 ? inputId.toString() : QString{}; const auto actor = inputActor;
    if (out) *out = {};
    if (outPlan) *outPlan = {};
    if (outRecords) *outRecords = {};
    if (!out || !identifier(id) || !identifier(m_instanceId)
        || !validatePackageRecoveryCatalogLimits(m_limits) || m_maximumDurationMs <= 0 || m_maximumDurationMs > 300000)
        return fail(error, "RECOVERY_STORED_CONTEXT_INVALID");
    try {
        PackageRecoveryProjectRecords projectRecords;quint64 selectedBytes=0;
        PackageOperationAuthorizationReceipt grant;
        PackageCaptureControl control; control.deadline = QDeadlineTimer(m_maximumDurationMs);
        control.isCancelled = [token] { return token && token->cancelled(); };
        control.authorize = [&](QString *reason) {
            const auto fresh = m_authorization.authorize({m_instanceId, actor, InstancePackageOperation::BackupRestore,
                PackageAuthorizationStage::Validate, actor.subjectId}, token);
            if (!fresh) return failed(fresh, reason);
            if (!grant.grantId.isEmpty() && grant.grantId != fresh.value().grantId)
                return fail(reason, "RECOVERY_PLAN_AUTHORIZATION_CHANGED");
            grant = fresh.value(); return true;
        };
        if (!control.check(error)) return false;
        const auto found = m_repository.findByJob(id, actor.subjectId);
        if (!found) return failed(found, error);
        if (!found.value() || !ownedSealed(*found.value(), id, actor, m_instanceId))
            return fail(error, "RECOVERY_STORED_SOURCE_NOT_SEALED");
        const auto current = *found.value(); const auto &generation = current.generation;
        PackageParticipantRegistry registry;
        if (!registerProductionPackageParticipants(&registry, error)) return false;
        PackageLimits manifestLimits; manifestLimits.maximumManifestBytes = RecoveryManifestMaximumBytes;
        PackageManifest manifest;
        if (QCryptographicHash::hash(generation.sourceManifest, QCryptographicHash::Sha256).toHex() != generation.source.manifestSha256
            || !PackageManifestCodec::decode(generation.sourceManifest, manifestLimits, &manifest, error)
            || manifest.packageId != generation.source.packageId || manifest.sourceSchemaVersion != generation.source.schemaVersion
            || manifest.sourceDeploymentId != generation.source.deploymentId
            || manifest.sourceIdentityDomainId != generation.source.identityDomainId
            || !PackageManifestValidator::validate(manifest, registry, manifestLimits).isValid())
            return fail(error, "RECOVERY_STORED_MANIFEST_MISMATCH");
        if (!control.check(error)) return false;
        auto keyResult = m_keys.readCurrent(generation.target.binding);
        if (!keyResult) return failed(keyResult, error);
        auto key = keyResult.takeValue(); WipeBytes wipeKey{key.key};
        const FrozenPackageKey frozenKey(key.key);
        if (!frozenKey.valid() || !sameBinding(key.target, generation.target.binding)
            || key.reference != generation.targetKeyReference || key.versionId != generation.targetKeyVersion)
            return fail(error, "RECOVERY_STORED_KEY_MISMATCH");
        OPENSSL_cleanse(key.key.data(), key.key.size()); key.key.clear();
        const auto sameKey = [&](QString *reason) {
            auto latest = m_keys.readCurrent(generation.target.binding);
            if (!latest) return failed(latest, reason);
            auto value = latest.takeValue(); WipeBytes wipe{value.key};
            return (value.key.size() == 32 && sameBinding(value.target, generation.target.binding)
                && value.reference == generation.targetKeyReference && value.versionId == generation.targetKeyVersion
                && CRYPTO_memcmp(value.key.constData(), frozenKey.view().data(), 32) == 0)
                || fail(reason, "RECOVERY_STORED_KEY_CHANGED");
        };
        auto readControl = control;
        readControl.authorize = [&](QString *reason) { return control.check(reason) && sameKey(reason); };
        if (!readControl.check(error)) return false;
        PackageRecoveryCatalogProjector projector(registry, m_limits);
        QCryptographicHash chunksHash(QCryptographicHash::Sha256);
        QByteArray record, recordHash; WipeBytes wipeRecord{record};
        QString participant; quint64 ordinal = 1, recordBytes = 0, records = 0, bytes = 0, chunks = 0;
        quint32 index = 1, count = 0;
        const auto visited = m_repository.visitChunks(generation.generationId, actor.subjectId, generation.rowVersion,
            readControl, [&](const PackageRecoveryEncryptedChunk &packet, QString *reason) {
                if (!readControl.check(reason)) return false;
                if (!validatePackageRecoveryEncryptedChunk(packet, reason) || packet.generationId != generation.generationId
                    || packet.recordOrdinal != ordinal || packet.chunkIndex != index || chunks >= generation.writtenChunks
                    || records >= generation.expectedRecords)
                    return fail(reason, "RECOVERY_STORED_CHUNK_ORDER_INVALID");
                if (index == 1) {
                    participant = packet.participantId; recordBytes = packet.recordBytes;
                    recordHash = packet.recordSha256; count = packet.chunkCount;
                    record.clear(); record.reserve(qsizetype(recordBytes));
                }
                if (packet.participantId != participant || packet.recordBytes != recordBytes
                    || packet.recordSha256 != recordHash || packet.chunkCount != count)
                    return fail(reason, "RECOVERY_STORED_RECORD_BINDING_CHANGED");
                QByteArray plaintext; WipeBytes wipePlaintext{plaintext};
                if (!PackageRecoveryChunkCipher::decrypt(generation, packet, frozenKey.view(), &plaintext, reason)) return false;
                if (quint64(record.size()) + quint64(plaintext.size()) > recordBytes)
                    return fail(reason, "RECOVERY_STORED_RECORD_LENGTH_INVALID");
                record.append(plaintext);
                const auto encoded = PackageRecoveryGenerationPackageCodec::encodeChunk(packet, reason);
                if (encoded.isEmpty()) return false;
                chunksHash.addData(encoded); chunksHash.addData(QByteArrayView("\n", 1)); ++chunks;
                if (index == count) {
                    if (quint64(record.size()) != recordBytes
                        || QCryptographicHash::hash(record, QCryptographicHash::Sha256).toHex() != recordHash
                        || recordBytes > generation.expectedPayloadBytes - bytes
                        || !projector.appendValidatedRecord(participant, record, reason))
                        return fail(reason, "RECOVERY_STORED_RECORD_INVALID");
                    if(outRecords&&!collectProjectRecord(participant,record,m_limits,projectRecords,selectedBytes,reason))return false;
                    if(outRecords&&selectedBytes>m_limits.maximumMetadataBytes-projector.metadataBytesUsed())
                        return fail(reason,"RECOVERY_PROJECT_RECORD_LIMIT");
                    ++records; bytes += recordBytes; ++ordinal; index = 1;
                    OPENSSL_cleanse(record.data(), record.size()); record.clear();
                } else ++index;
                return true;
            });
        if (!visited) return failed(visited, error);
        if (visited.value() != chunks || chunks != generation.writtenChunks || index != 1
            || records != generation.expectedRecords || bytes != generation.expectedPayloadBytes
            || chunksHash.result().toHex() != generation.encryptedChunksSha256)
            return fail(error, "RECOVERY_STORED_CONTENT_MISMATCH");
        PackageRecoveryCatalog catalog;
        if (!projector.finish(manifest.sourceSchemaVersion, true, &catalog, error)
            || !finalizePackageRecoverySourceCatalog(manifest, registry, m_limits, &catalog, error)) return false;
        if (catalog.catalogSha256 != generation.source.catalogSha256)
            return fail(error, "RECOVERY_STORED_CATALOG_MISMATCH");
        if(outRecords&&selectedBytes>m_limits.maximumMetadataBytes-projector.metadataBytesUsed())
            return fail(error,"RECOVERY_PROJECT_RECORD_LIMIT");
        if (!readControl.check(error)) return false;
        const auto target = m_target.capture(readControl, m_limits);
        if (!target) return failed(target, error);
        if (!validatePackageRecoveryTargetSnapshot(target.value()) || !sameBinding(target.value().binding, generation.target.binding))
            return fail(error, "RECOVERY_STORED_TARGET_CHANGED");
        PackageRecoveryStoredPlan answer;
        if (outPlan) {
            const PackageRecoveryDependencyRequest request{target.value().binding, manifest.sourceDeploymentId,
                manifest.sourceIdentityDomainId, generation.source.encryptedSha256, catalog.catalogSha256,
                catalog.externalSecretRefs, catalog.requiredNodeIds};
            if (!readControl.check(error)) return false;
            const auto dependency = m_dependencies.readCurrent(request);
            if (!dependency) return failed(dependency, error);
            if (!validatePackageRecoveryDependencyEvidence(dependency.value(), request, error)
                || !readControl.check(error)) return false;
            const auto &s = generation.source;
            const PackageRecoverySourceEvidence evidence{current.job.artifactId, s.packageId, s.deploymentId,
                s.identityDomainId, s.schemaVersion, s.encryptedSha256, s.manifestSha256,
                s.validationReportSha256, s.stagingReportSha256, catalog.catalogSha256};
            answer.generationId = generation.generationId; answer.generationRowVersion = generation.rowVersion;
            answer.encryptedChunksSha256 = generation.encryptedChunksSha256;
            if (!buildIsolatedPackageRecoveryPlan(current.job, evidence, catalog, target.value(), dependency.value(),
                actor, grant, m_clock(), &answer.plan, error)) return false;
        }
        // Outside the chunk reader's snapshot: cancellation or any lifecycle /
        // row change while reading revokes the entire result, including metadata.
        if (!readControl.check(error)) return false;
        const auto latest = m_repository.findByJob(id, actor.subjectId);
        if (!latest) return failed(latest, error);
        if (!latest.value() || !ownedSealed(*latest.value(), id, actor, m_instanceId)
            || !sameStored(current, *latest.value())) return fail(error, "RECOVERY_STORED_SOURCE_CHANGED");
        if (!readControl.check(error)) return false;
        const auto finalAuthorization = [&](QString *reason) {
            if (!control.check(reason)) return false;
            const auto fresh = m_authorization.authorize({m_instanceId, actor, InstancePackageOperation::BackupRestore,
                finalStage, actor.subjectId}, token);
            if (!fresh) return failed(fresh, reason);
            if (control.deadline.hasExpired() || (token && token->cancelled()))
                return fail(reason, "RECOVERY_STORED_DEADLINE_OR_CANCELLED");
            return fresh.value().grantId == grant.grantId || fail(reason, "RECOVERY_PLAN_AUTHORIZATION_CHANGED");
        };
        // A provider read can race a grant/key update. Recheck both after the
        // requested final stage, then authorize once more after reading the key.
        if (!finalAuthorization(error) || !sameKey(error) || !finalAuthorization(error)) return false;
        if (outPlan && (!m_clock().isValid() || m_clock() >= answer.plan.expiresAtUtc))
            return fail(error, "RECOVERY_PLAN_EXPIRED");
        *out = {generation, current.job, std::move(manifest), std::move(catalog)};
        if (outPlan) *outPlan = std::move(answer);
        if (outRecords) *outRecords = std::move(projectRecords);
        return true;
    } catch (...) { return fail(error, "RECOVERY_STORED_PROVIDER_FAILED"); }
}

bool PackageRecoveryStoredSourceService::analyse(QStringView id, const PackageOperationActor &actor,
    const PackageCancellationToken *token, PackageRecoveryStoredSource *out, QString *error) {
    return derive(id, actor, token, out, nullptr, error);
}
bool PackageRecoveryStoredSourceService::createPlan(QStringView id, const PackageOperationActor &inputActor,
    const PackageCancellationToken *token, PackageRecoveryStoredPlan *out, QString *error) {
    // id and actor may refer to the previous result's nested plan.
    const auto ownedId = id.size() <= 64 ? id.toString() : QString{}; const auto actor = inputActor;
    if (out) *out = {};
    if (!out) return fail(error, "RECOVERY_STORED_CONTEXT_INVALID");
    PackageRecoveryStoredSource source;
    return derive(ownedId, actor, token, &source, out, error);
}
bool PackageRecoveryStoredSourceService::checkBeforeCommit(const PackageRecoveryStoredPlan &input,
    const PackageOperationActor &inputActor, const PackageCancellationToken *token,
    PackageRecoveryCommitCheck *out, QString *error) {
    return check(input,inputActor,token,out,nullptr,error);
}
bool PackageRecoveryStoredSourceService::checkProjectRecordsBeforeCommit(const PackageRecoveryStoredPlan &input,
    const PackageOperationActor &actor,const PackageCancellationToken *token,PackageRecoveryCommitCheck *out,
    PackageRecoveryProjectRecords *records,QString *error){
    if(!records){if(out)*out={};return fail(error,"RECOVERY_STORED_CONTEXT_INVALID");}
    return check(input,actor,token,out,records,error);
}
bool PackageRecoveryStoredSourceService::check(const PackageRecoveryStoredPlan &input,
    const PackageOperationActor &inputActor,const PackageCancellationToken *token,
    PackageRecoveryCommitCheck *out,PackageRecoveryProjectRecords *outRecords,QString *error){
    const auto stored = input; const auto actor = inputActor;
    if (out) *out = {};
    if (outRecords) *outRecords = {};
    const auto &plan = stored.plan;
    if (!out || !identifier(stored.generationId) || !stored.generationRowVersion
        || stored.encryptedChunksSha256.size() != 64 || !validatePackageRecoveryPlan(plan, error)
        || !sameActor(plan.actor, actor)) return fail(error, "RECOVERY_STORED_PLAN_INVALID");
    try {
        const QDeadlineTimer deadline(m_maximumDurationMs);
        const auto now = m_clock();
        if (!now.isValid() || now < plan.createdAtUtc || now >= plan.expiresAtUtc)
            return fail(error, "RECOVERY_PLAN_EXPIRED");
        PackageRecoveryStoredPlan fresh; PackageRecoveryStoredSource source;
        PackageRecoveryProjectRecords records;
        if (!derive(plan.jobId, actor, token, &source, &fresh, error, PackageAuthorizationStage::Commit,outRecords?&records:nullptr)) return false;
        if (stored.generationId != fresh.generationId || stored.generationRowVersion != fresh.generationRowVersion
            || stored.encryptedChunksSha256 != fresh.encryptedChunksSha256
            || plan.jobId != fresh.plan.jobId || plan.jobRowVersion != fresh.plan.jobRowVersion
            || !sameSource(plan.source, fresh.plan.source)) return fail(error, "RECOVERY_PLAN_SOURCE_CHANGED");
        if (!sameTarget(plan.target, fresh.plan.target)) return fail(error, "RECOVERY_PLAN_TARGET_CHANGED");
        if (plan.dependencies.evidenceSha256 != fresh.plan.dependencies.evidenceSha256)
            return fail(error, "RECOVERY_PLAN_DEPENDENCIES_CHANGED");
        if (plan.grantId != fresh.plan.grantId || !sameActor(plan.actor, fresh.plan.actor))
            return fail(error, "RECOVERY_PLAN_AUTHORIZATION_CHANGED");
        if (decisions(plan) != decisions(fresh.plan) || plan.blockers != fresh.plan.blockers)
            return fail(error, "RECOVERY_PLAN_DECISIONS_CHANGED");
        const auto checked = m_clock();
        if (deadline.hasExpired() || !checked.isValid() || checked < plan.createdAtUtc
            || checked >= plan.expiresAtUtc || (token && token->cancelled()))
            return fail(error, "RECOVERY_PLAN_EXPIRED_OR_CANCELLED");
        *out = {plan.planId, true, false, false, fresh.plan.blockers, checked.toUTC(),
            plan.target.inventorySha256 == fresh.plan.target.inventorySha256, fresh.plan.target.inventorySha256};
        if(outRecords)*outRecords=std::move(records);
        return true;
    } catch (...) { return fail(error, "RECOVERY_STORED_PROVIDER_FAILED"); }
}
} // namespace powercommscada::project
