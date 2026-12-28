#pragma once
#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"
#include "powercommscada/project/IEngineeringSetupRepository.h"
#include "powercommscada/project/ForwardConfigurationCapture.h"
#include <memory>
namespace powercommscada::persistence::mysql {
class MySqlEngineeringSetupRepository final:public project::IEngineeringSetupRepository {
public:
    static DbResult<std::unique_ptr<MySqlEngineeringSetupRepository>> connect(const MySqlProbeConfig &,QStringView password);
    ~MySqlEngineeringSetupRepository() override;
    DbResult<QJsonObject> publicationImpact(QStringView,QStringView) override;
    DbResult<project::EngineeringSnapshot> snapshot(QStringView,QStringView) override;
    DbResult<project::EngineeringSnapshot> siteSnapshot(QStringView,QStringView) override;
    // Internal candidate only; does not establish full configuration coverage.
    DbResult<project::ForwardBackupInventory> forwardBackupInventory(QStringView,QStringView,
        const project::ForwardConfigurationCaptureControl &) override;
    DbResult<project::EngineeringInputState> inputState(QStringView,QStringView) override;
    DbResult<project::PublishedConfigurationPage> publishedPage(QStringView,QStringView,const project::PublishedConfigurationQuery &) override;
    DbResult<std::optional<project::EngineeringInspectionTask>> inspection(QStringView,QStringView) override;
    DbResult<project::EngineeringInspectionTask> startInspection(const project::EngineeringInputState &,const project::EngineeringWriteContext &) override;
    DbResult<project::EngineeringInspectionTask> stepInspection(QStringView,QStringView,quint64,bool,const project::EngineeringWriteContext &) override;
    DbResult<std::optional<project::EngineeringStagingTask>> staging(QStringView,QStringView) override;
    DbResult<project::EngineeringStagingTask> startStaging(QStringView,QStringView,const project::EngineeringWriteContext &) override;
    DbResult<project::EngineeringStagingTask> stepStaging(QStringView,QStringView,quint64,QStringView,const project::EngineeringWriteContext &) override;
    DbResult<project::EngineeringStagingPage> stagingPage(QStringView,QStringView,const project::EngineeringStagingPageQuery &) override;
    DbResult<project::EngineeringStagingTask> reviewStaging(QStringView,QStringView,quint64,const project::EngineeringWriteContext &) override;
    DbResult<project::EngineeringStagingTask> prepareStaging(QStringView,QStringView,quint64,const project::EngineeringWriteContext &) override;
    DbResult<project::EngineeringStagingTask> commitStaging(QStringView,QStringView,quint64,const project::EngineeringWriteContext &) override;
    DbResult<project::EngineeringStagingTask> verifyStaging(QStringView,QStringView,quint64,const project::EngineeringWriteContext &) override;
    DbResult<project::EngineeringStagingTask> decideStaging(QStringView,QStringView,quint64,QStringView,QStringView,QStringView,const project::EngineeringWriteContext &) override;
    DbResult<QJsonArray> stagingOwners(QStringView,QStringView,quint64) override;
    /// Minimal presentation metadata; never returns input files or source parameters.
    DbResult<QString> projectScheme(QStringView projectId,QStringView revisionId);
    DbResult<project::EngineeringWriteResult> initialize(QStringView,QStringView,quint64,QStringView,QStringView,const project::EngineeringWriteContext &,const QJsonObject &stationInfo={}) override;
    DbResult<project::EngineeringWriteResult> save(const project::EngineeringInputState &,quint64,const QByteArray &,const project::EngineeringWriteContext &) override;
    DbResult<project::EngineeringWriteResult> generate(const project::EngineeringSnapshot &,const project::EngineeringPlan &,const project::EngineeringWriteContext &) override;
    DbResult<project::EngineeringWriteResult> importForwardConfiguration(const project::EngineeringInputState &,
        const project::ForwardBackupInventory &,QByteArrayView,const QHash<QString,QString> &,const project::EngineeringWriteContext &) override;
    DbResult<std::optional<project::EngineeringOperationRecord>> operation(QStringView,QStringView) override;
private:
    persistence::DbResult<project::EngineeringStagingTask> verifyOrCommitStaging(QStringView,QStringView,quint64,const project::EngineeringWriteContext &,bool);
    class Impl;
    explicit MySqlEngineeringSetupRepository(std::unique_ptr<Impl>);
    std::unique_ptr<Impl> m_impl;
};
}
