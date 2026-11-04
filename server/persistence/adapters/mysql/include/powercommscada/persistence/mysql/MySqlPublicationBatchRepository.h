#pragma once
#include "powercommscada/project/PublicationBatch.h"
#include "MySqlConnectionProbe.h"
#include <memory>
#include <powercomm/forwardwire/RuntimeBundleBudget.h>
namespace powercommscada::persistence::mysql {
class MySqlPublicationBatchRepository final:public project::IPublicationBatchRepository {
public:
    static DbResult<std::unique_ptr<MySqlPublicationBatchRepository>> connect(const MySqlProbeConfig &,QStringView, std::shared_ptr<PowerComm::ForwardWire::RuntimeBundleBudget> budget = {});
    ~MySqlPublicationBatchRepository() override;
    DbResult<QJsonObject> sources(QStringView,QStringView) override;
    DbResult<project::PublicationBatch> create(const project::PublicationBatchCreate &,const identity::CurrentSessionResult &) override;
    DbResult<std::optional<project::PublicationBatch>> find(QStringView,QStringView) override;
    DbResult<std::optional<project::PublicationBatch>> operation(QStringView,QStringView) override;
    DbResult<project::PublicationBatch> command(const project::PublicationBatchCommand &,const identity::CurrentSessionResult &) override;
    DbResult<quint64> recover() override;
private:
    class Impl;explicit MySqlPublicationBatchRepository(std::unique_ptr<Impl>);std::unique_ptr<Impl> m_impl;
};
}
