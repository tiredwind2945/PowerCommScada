#pragma once
#include "powercommscada/project/EngineeringSetup.h"
#include "powercommscada/project/EngineeringInspection.h"
#include "powercommscada/project/EngineeringStaging.h"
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
};
struct PublishedConfigurationPage {
    Project project;
    ProjectRevision revision;
    QList<Channel> channels;
    equipment::EquipmentDirectoryRecord directory;
    QList<LogicalPoint> points;
    qsizetype pointCount=0;
    QString nextAfterPointId;
};
class IEngineeringSetupRepository {
public:
    virtual ~IEngineeringSetupRepository()=default;
    /// One consistent read; a missing setup is represented by rowVersion=0.
    virtual persistence::DbResult<EngineeringSnapshot> snapshot(QStringView projectId,QStringView revisionId)=0;
    /// Consistent input/provenance and counts; never loads points, channels or scenes.
    virtual persistence::DbResult<EngineeringInputState> inputState(QStringView projectId,QStringView revisionId)=0;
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
        quint64 expectedProjectRowVersion,QStringView name,QStringView scheme,const EngineeringWriteContext &)=0;
    virtual persistence::DbResult<EngineeringWriteResult> save(const EngineeringInputState &,quint64 expectedSetupRowVersion,
        const QByteArray &setupJson,const EngineeringWriteContext &)=0;
    virtual persistence::DbResult<EngineeringWriteResult> generate(const EngineeringSnapshot &,const EngineeringPlan &,
        const EngineeringWriteContext &)=0;
    virtual persistence::DbResult<std::optional<EngineeringOperationRecord>> operation(QStringView projectId,QStringView operationId)=0;
};
} // namespace powercommscada::project
