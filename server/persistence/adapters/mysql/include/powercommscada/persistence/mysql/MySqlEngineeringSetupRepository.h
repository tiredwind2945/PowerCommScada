#pragma once
#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"
#include "powercommscada/project/IEngineeringSetupRepository.h"
#include <memory>
namespace powercommscada::persistence::mysql {
class MySqlEngineeringSetupRepository final:public project::IEngineeringSetupRepository {
public:
    static DbResult<std::unique_ptr<MySqlEngineeringSetupRepository>> connect(const MySqlProbeConfig &,QStringView password);
    ~MySqlEngineeringSetupRepository() override;
    DbResult<project::EngineeringSnapshot> snapshot(QStringView,QStringView) override;
    /// Minimal presentation metadata; never returns input files or source parameters.
    DbResult<QString> projectScheme(QStringView projectId,QStringView revisionId);
    DbResult<project::EngineeringWriteResult> initialize(QStringView,QStringView,quint64,QStringView,QStringView,const project::EngineeringWriteContext &) override;
    DbResult<project::EngineeringWriteResult> save(const project::EngineeringSnapshot &,quint64,const QByteArray &,const project::EngineeringWriteContext &) override;
    DbResult<project::EngineeringWriteResult> generate(const project::EngineeringSnapshot &,const project::EngineeringPlan &,const project::EngineeringWriteContext &) override;
    DbResult<std::optional<project::EngineeringOperationRecord>> operation(QStringView,QStringView) override;
private:
    class Impl;
    explicit MySqlEngineeringSetupRepository(std::unique_ptr<Impl>);
    std::unique_ptr<Impl> m_impl;
};
}
