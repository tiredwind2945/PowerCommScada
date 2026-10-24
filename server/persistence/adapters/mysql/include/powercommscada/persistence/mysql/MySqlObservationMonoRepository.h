#pragma once
#include "powercommscada/alarm/IObservationMonoRepository.h"
#include "MySqlConnectionProbe.h"
#include <memory>
namespace powercommscada::persistence::mysql {
class MySqlObservationMonoRepository final:public alarm::IObservationMonoRepository {
public:
 ~MySqlObservationMonoRepository() override;
 static DbResult<std::unique_ptr<MySqlObservationMonoRepository>> connect(const MySqlProbeConfig &,QStringView password);
 DbResult<alarm::ObservationMonoBoundary> capture(const integration::forward_::AlarmRecoveryAnchor &,const realtime::PointPartitionSnapshot &) override;
 DbResult<alarm::ObservationMonoCommit> consume(QStringView,quint64,realtime::UtcInstant) override;
 DbResult<std::optional<alarm::ObservationMonoCheckpoint>> head(QStringView) override;
 DbResult<std::optional<alarm::ObservationMonoBoundary>> monoBoundary(QStringView) override;
private:
 class Impl;explicit MySqlObservationMonoRepository(std::unique_ptr<Impl>);std::unique_ptr<Impl> m_impl;
};
}
