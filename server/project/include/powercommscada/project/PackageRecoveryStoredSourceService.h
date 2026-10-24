#pragma once

#include "powercommscada/project/IPackageRecoveryIsolationRepository.h"
#include "powercommscada/project/PackageRecoveryPlanningService.h"
#include "powercommscada/project/PackageRecoverySourceCatalog.h"
#include "powercommscada/project/Project.h"
#include "powercommscada/project/ProjectRevision.h"
#include "powercommscada/project/Channel.h"
#include "powercommscada/project/LogicalPoint.h"
#include "powercommscada/project/EngineeringSetup.h"
#include "powercommscada/project/ForwardingConfiguration.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "powercommscada/project/ControlPackageCodec.h"
#include "powercommscada/identity/IdentityAdministration.h"
#include "powercommscada/equipment/EquipmentScope.h"

namespace powercommscada::project {

struct PackageRecoveryStoredSource {
    PackageRecoveryGeneration generation;
    PackageJob job;
    PackageManifest manifest;
    PackageRecoveryCatalog catalog;
};

struct PackageRecoveryStoredPlan {
    QString generationId;
    quint64 generationRowVersion = 0;
    QByteArray encryptedChunksSha256;
    PackageRecoveryPlan plan;
};
struct PackageRecoveryProjectRecord { Project value; QByteArray sourceSha256; };
struct PackageRecoveryRevisionRecord { ProjectRevision value; QByteArray sourceSha256,numberSourceSha256; bool runtimeArtifactRemoved=false; };
struct PackageRecoveryChannelRecord { Channel value; QByteArray sourceSha256; };
struct PackageRecoveryLogicalPointRecord { LogicalPoint value; QByteArray sourceSha256; QVector<QByteArray> bindingSourceSha256; };
struct PackageRecoveryPointAssignmentRecord { equipment::PointAssignmentRecord value; QByteArray sourceSha256; };
struct PackageRecoveryEquipmentRecord { equipment::EquipmentDirectoryRecord value; QByteArray sourceSha256; };
struct PackageRecoveryScreenRecord { screens::ScreenSceneRecord value; QByteArray sourceSha256; };
struct PackageRecoveryEngineeringRecord { EngineeringSetupRecord value; QByteArray sourceSha256; };
struct PackageRecoveryForwardingRecord { ForwardingConfigurationRecord value; QByteArray sourceSha256; };
struct PackageRecoveryAlarmRuleRecord { alarm::AlarmRuleRecord value; QByteArray sourceSha256; };
// Bounded strictly typed envelopes retain the original payload+LF dataset
// digest even when BackupRestore forces a command into archived history.
struct PackageRecoveryControlCommandRecord { control::ControlCommand value; QByteArray authenticatedEnvelope; };
struct PackageRecoveryControlRecoveryRecord { control::ControlRecoveryRecord value; QByteArray authenticatedEnvelope; };
struct PackageRecoveryControlOperationRecord { ControlTargetOperationRecord value; QByteArray authenticatedEnvelope; };
struct PackageRecoveryControlTargetRecord { control::ControlTargetSet value; QByteArray sourceSha256; };
// Source evidence for scene validation only. This does not install a subject,
// authorize it or turn DisableAndReviewTrust into an execution permission.
struct PackageRecoverySystemSubjectEvidence { identity::SystemSubject value; QByteArray sourceSha256; };
struct PackageRecoveryProjectRecords {
    QVector<PackageRecoveryProjectRecord> projects;
    QVector<PackageRecoveryRevisionRecord> revisions;
    QVector<PackageRecoveryChannelRecord> channels;
    QVector<PackageRecoveryLogicalPointRecord> points;
    QVector<PackageRecoveryEquipmentRecord> equipment;
    QVector<PackageRecoveryPointAssignmentRecord> pointAssignments;
    QVector<PackageRecoveryScreenRecord> screens;
    QVector<PackageRecoveryEngineeringRecord> engineering;
    QVector<PackageRecoveryForwardingRecord> forwarding;
    QVector<PackageRecoveryAlarmRuleRecord> alarmRules;
    QVector<PackageRecoveryControlTargetRecord> controlTargets;
    QVector<PackageRecoveryControlCommandRecord> controlCommands;
    QVector<PackageRecoveryControlRecoveryRecord> controlRecovery;
    QVector<PackageRecoveryControlOperationRecord> controlOperations;
    QVector<PackageRecoverySystemSubjectEvidence> systemSubjectEvidence;
};

// Owned by the bounded worker owning the repositories. Reads only a currently
// Sealed/Isolated generation; never uses an upload artifact or source key.
// No plaintext visitor, SQL installation, lifecycle mutation or activation.
class PackageRecoveryStoredSourceService final {
public:
    using Clock = std::function<QDateTime()>;
    PackageRecoveryStoredSourceService(QString instanceId,
        IPackageRecoveryIsolationRepository &, IPackageRecoveryTargetRepository &,
        IPackageRecoveryDependencyProvider &, IPackageRecoveryIsolationKeyProvider &,
        PackageOperationAuthorization &, PackageRecoveryCatalogLimits = {},
        qint64 maximumDurationMs = 30000, Clock = {});
    bool analyse(QStringView jobId, const PackageOperationActor &,
        const PackageCancellationToken *, PackageRecoveryStoredSource *, QString *error = nullptr);
    bool createPlan(QStringView jobId, const PackageOperationActor &,
        const PackageCancellationToken *, PackageRecoveryStoredPlan *, QString *error = nullptr);
    bool checkBeforeCommit(const PackageRecoveryStoredPlan &, const PackageOperationActor &,
        const PackageCancellationToken *, PackageRecoveryCommitCheck *, QString *error = nullptr);
    // Bounded selected domain values only, emitted after the complete source
    // and original plan pass. Runtime artifacts are omitted; no arbitrary sink.
    bool checkProjectRecordsBeforeCommit(const PackageRecoveryStoredPlan &,const PackageOperationActor &,
        const PackageCancellationToken *,PackageRecoveryCommitCheck *,PackageRecoveryProjectRecords *,QString *error=nullptr);
private:
    bool check(const PackageRecoveryStoredPlan &,const PackageOperationActor &,
        const PackageCancellationToken *,PackageRecoveryCommitCheck *,PackageRecoveryProjectRecords *,QString *);
    bool derive(QStringView jobId, const PackageOperationActor &,
        const PackageCancellationToken *, PackageRecoveryStoredSource *,
        PackageRecoveryStoredPlan *, QString *error,
        PackageAuthorizationStage finalStage = PackageAuthorizationStage::Validate,
        PackageRecoveryProjectRecords * = nullptr);
    QString m_instanceId;
    IPackageRecoveryIsolationRepository &m_repository;
    IPackageRecoveryTargetRepository &m_target;
    IPackageRecoveryDependencyProvider &m_dependencies;
    IPackageRecoveryIsolationKeyProvider &m_keys;
    PackageOperationAuthorization &m_authorization;
    PackageRecoveryCatalogLimits m_limits;
    qint64 m_maximumDurationMs;
    Clock m_clock;
};
} // namespace powercommscada::project
