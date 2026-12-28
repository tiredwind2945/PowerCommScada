#pragma once
#include "powercommscada/project/EngineeringSetup.h"
#include "powercommscada/project/EngineeringInspection.h"
#include "powercommscada/project/EngineeringStaging.h"
#include "powercommscada/project/EngineeringGenerationOperation.h"
#include "powercommscada/project/ForwardConfigurationCapture.h"
#include "powercommscada/persistence/DbContracts.h"
#include "powercommscada/identity/audit/AuditContext.h"
#include <functional>
#include <optional>

namespace powercommscada::project {
struct EngineeringWriteContext {
    QString operationId,actorUserId;
    QByteArray requestSha256;
    identity::audit::AuditContext auditContext;
    std::function<bool()> authorize;
};
struct EngineeringWriteResult {
    EngineeringOperationRecord operation;
    bool replayed=false;
};
// A published directory page is independent of the editable setup snapshot:
// it never loads raw files, generated baselines, scenes or all logical points.
struct PublishedConfigurationQuery {
    QString afterPointId, channelId, equipmentId, text;
    int limit=50;
    quint64 expectedRevisionRowVersion=0;
    QString pointKind;
    int pageNumber=0;
    bool lastPage=false;
};
struct PublishedConfigurationPage {
    Project project;
    ProjectRevision revision;
    QList<Channel> channels;
    equipment::EquipmentDirectoryRecord directory;
    QList<LogicalPoint> points;
    qsizetype pointCount=0;
    QString nextAfterPointId;
    qsizetype totalCount=0;
    int pageNumber=0,totalPages=0;
    QString afterPointId;
};
class IEngineeringSetupRepository {
public:
    virtual ~IEngineeringSetupRepository()=default;
    /// One consistent read; a missing setup is represented by rowVersion=0.
    virtual persistence::DbResult<EngineeringSnapshot> snapshot(QStringView projectId,QStringView revisionId)=0;
    // A site read only needs the input and equipment at one revision.
    virtual persistence::DbResult<EngineeringSnapshot> siteSnapshot(QStringView projectId,QStringView revisionId)
    { return snapshot(projectId,revisionId); }

    virtual persistence::DbResult<QJsonObject> publicationImpact(QStringView,QStringView) {
        return persistence::DbResult<QJsonObject>::failure({persistence::DbErrorCode::Unavailable,
            QStringLiteral("发布影响核对不可用"),QStringLiteral("PUBLICATION_IMPACT_UNAVAILABLE"),false});
    }
    /// Consistent input/provenance and counts; never loads points, channels or scenes.
    virtual persistence::DbResult<EngineeringInputState> inputState(QStringView projectId,QStringView revisionId)=0;
    virtual persistence::DbResult<ForwardBackupInventory> forwardBackupInventory(QStringView,QStringView,
        const ForwardConfigurationCaptureControl &) {
        return persistence::DbResult<ForwardBackupInventory>::failure({persistence::DbErrorCode::Unavailable,
            QStringLiteral("采集转发备份尚不可用"),QStringLiteral("FORWARD_BACKUP_UNAVAILABLE"),false});
    }
    virtual persistence::DbResult<PublishedConfigurationPage> publishedPage(
        QStringView,QStringView,const PublishedConfigurationQuery &)
    {
        return persistence::DbResult<PublishedConfigurationPage>::failure({
            persistence::DbErrorCode::Unavailable,QStringLiteral("已发布点目录分页不可用"),
            QStringLiteral("ENGINEERING_PAGE_UNAVAILABLE"),false});
    }
    virtual persistence::DbResult<std::optional<EngineeringInspectionTask>> inspection(QStringView,QStringView)=0;
    virtual persistence::DbResult<EngineeringInspectionTask> startInspection(const EngineeringInputState &,const EngineeringWriteContext &)=0;
    virtual persistence::DbResult<EngineeringInspectionTask> stepInspection(QStringView projectId,QStringView taskId,quint64 expectedVersion,bool cancel,const EngineeringWriteContext &)=0;
    virtual persistence::DbResult<std::optional<EngineeringStagingTask>> staging(QStringView,QStringView) {return persistence::DbResult<std::optional<EngineeringStagingTask>>::failure({persistence::DbErrorCode::Unavailable,QStringLiteral("候选暂存不可用"),QStringLiteral("ENGINEERING_STAGING_UNAVAILABLE"),false});}
    virtual persistence::DbResult<EngineeringStagingTask> startStaging(QStringView,QStringView,const EngineeringWriteContext &) {return persistence::DbResult<EngineeringStagingTask>::failure({persistence::DbErrorCode::Unavailable,QStringLiteral("候选暂存不可用"),QStringLiteral("ENGINEERING_STAGING_UNAVAILABLE"),false});}
    virtual persistence::DbResult<EngineeringStagingTask> stepStaging(QStringView,QStringView,quint64,QStringView,const EngineeringWriteContext &) {return persistence::DbResult<EngineeringStagingTask>::failure({persistence::DbErrorCode::Unavailable,QStringLiteral("候选暂存不可用"),QStringLiteral("ENGINEERING_STAGING_UNAVAILABLE"),false});}
    virtual persistence::DbResult<EngineeringStagingPage> stagingPage(QStringView,QStringView,const EngineeringStagingPageQuery &) {return persistence::DbResult<EngineeringStagingPage>::failure({persistence::DbErrorCode::Unavailable,QStringLiteral("候选暂存不可用"),QStringLiteral("ENGINEERING_STAGING_UNAVAILABLE"),false});}
    virtual persistence::DbResult<EngineeringStagingTask> commitStaging(QStringView,QStringView,quint64,const EngineeringWriteContext &) {return persistence::DbResult<EngineeringStagingTask>::failure({persistence::DbErrorCode::Unavailable,QStringLiteral("草稿提交不可用"),QStringLiteral("ENGINEERING_COMMIT_UNAVAILABLE"),false});}
    virtual persistence::DbResult<EngineeringStagingTask> verifyStaging(QStringView,QStringView,quint64,const EngineeringWriteContext &) {return persistence::DbResult<EngineeringStagingTask>::failure({persistence::DbErrorCode::Unavailable,QStringLiteral("整套准备核验不可用"),QStringLiteral("ENGINEERING_VERIFICATION_UNAVAILABLE"),false});}
    virtual persistence::DbResult<EngineeringStagingTask> prepareStaging(QStringView,QStringView,quint64,const EngineeringWriteContext &) {return persistence::DbResult<EngineeringStagingTask>::failure({persistence::DbErrorCode::Unavailable,QStringLiteral("草稿准备不可用"),QStringLiteral("ENGINEERING_PREPARATION_UNAVAILABLE"),false});}
    virtual persistence::DbResult<EngineeringStagingTask> reviewStaging(QStringView,QStringView,quint64,const EngineeringWriteContext &) {return persistence::DbResult<EngineeringStagingTask>::failure({persistence::DbErrorCode::Unavailable,QStringLiteral("候选复核不可用"),QStringLiteral("ENGINEERING_REVIEW_UNAVAILABLE"),false});}
    virtual persistence::DbResult<EngineeringStagingTask> decideStaging(QStringView,QStringView,quint64,QStringView,QStringView,QStringView,const EngineeringWriteContext &) {return persistence::DbResult<EngineeringStagingTask>::failure({persistence::DbErrorCode::Unavailable,QStringLiteral("候选处理不可用"),QStringLiteral("ENGINEERING_REVIEW_UNAVAILABLE"),false});}
    virtual persistence::DbResult<QJsonArray> stagingOwners(QStringView,QStringView,quint64) {return persistence::DbResult<QJsonArray>::failure({persistence::DbErrorCode::Unavailable,QStringLiteral("设备目录不可用"),QStringLiteral("ENGINEERING_REVIEW_UNAVAILABLE"),false});}
    virtual persistence::DbResult<EngineeringWriteResult> initialize(QStringView projectId,QStringView revisionId,
        quint64 expectedProjectRowVersion,QStringView name,QStringView scheme,const EngineeringWriteContext &,const QJsonObject &stationInfo={})=0;
    virtual persistence::DbResult<EngineeringWriteResult> save(const EngineeringInputState &,quint64 expectedSetupRowVersion,
        const QByteArray &setupJson,const EngineeringWriteContext &)=0;
    virtual persistence::DbResult<EngineeringWriteResult> generate(const EngineeringSnapshot &,const EngineeringPlan &,
        const EngineeringWriteContext &)=0;
    // The service must calculate zipSha256 from the exact uploaded ZIP,
    // authorize all mapped target nodes, and recheck current session rights.
    virtual persistence::DbResult<EngineeringWriteResult> importForwardConfiguration(
        const EngineeringInputState &,const ForwardBackupInventory &,QByteArrayView,const QHash<QString,QString> &,
        const EngineeringWriteContext &) {
        return persistence::DbResult<EngineeringWriteResult>::failure({persistence::DbErrorCode::Unavailable,
            QStringLiteral("采集转发导入尚不可用"),QStringLiteral("FORWARD_IMPORT_UNAVAILABLE"),false});
    }
    virtual persistence::DbResult<std::optional<EngineeringOperationRecord>> operation(QStringView projectId,QStringView operationId)=0;

    // These endpoints remain unavailable until a durable, externally fenced
    // epoch authority and an atomic generation implementation are installed.
    // freshnessProof is an opaque authority-issued grant bound to the complete
    // identity and epoch. A random client-generated operation ID alone cannot
    // establish freshness after recovery of an older database snapshot.
    // Implementations must hold the epoch fence through database commit, take
    // the project lock before the operation lock and recheck authorization.
    virtual persistence::DbResult<EngineeringGenerationOperation> registerGeneration(
        const EngineeringGenerationBinding &,QByteArrayView /*freshnessProof*/,const EngineeringWriteContext &)
    {
        return persistence::DbResult<EngineeringGenerationOperation>::failure({persistence::DbErrorCode::Unavailable,
            QStringLiteral("工程生成终态尚不可用"),QStringLiteral("ENGINEERING_TERMINAL_UNAVAILABLE"),false});
    }
    // A missing row is only an observation; it never proves that a delayed
    // registration or generation cannot commit.
    virtual persistence::DbResult<std::optional<EngineeringGenerationOperation>> generationOperation(
        const EngineeringGenerationBinding &,const EngineeringWriteContext &)
    {
        return persistence::DbResult<std::optional<EngineeringGenerationOperation>>::failure({persistence::DbErrorCode::Unavailable,
            QStringLiteral("工程生成终态尚不可用"),QStringLiteral("ENGINEERING_TERMINAL_UNAVAILABLE"),false});
    }
    // If no row exists, a valid freshness proof must permit inserting a sealed
    // tombstone under the same lock. An unknown commit result stays unknown.
    virtual persistence::DbResult<EngineeringGenerationOperation> sealGeneration(
        const EngineeringGenerationBinding &,QByteArrayView /*freshnessProof*/,const EngineeringWriteContext &)
    {
        return persistence::DbResult<EngineeringGenerationOperation>::failure({persistence::DbErrorCode::Unavailable,
            QStringLiteral("工程生成终态尚不可用"),QStringLiteral("ENGINEERING_TERMINAL_UNAVAILABLE"),false});
    }
};
} // namespace powercommscada::project
