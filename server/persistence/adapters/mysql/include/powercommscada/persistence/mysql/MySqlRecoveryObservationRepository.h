#pragma once
#include "powercommscada/alarm/IRecoveryObservationRepository.h"
#include "powercommscada/alarm/ObservationRecovery.h"
#include "MySqlConnectionProbe.h"
#include <memory>
namespace PowerComm::ForwardWire::Recovery {class ValidatedGroup;}
namespace powercommscada::persistence::mysql {
class MySqlRecoveryObservationRepository final:public alarm::IRecoveryObservationRepository,public alarm::IObservationRecoveryRepository {
public:
    ~MySqlRecoveryObservationRepository() override;
    static DbResult<std::unique_ptr<MySqlRecoveryObservationRepository>> connect(const MySqlProbeConfig &,QStringView password);
    DbResult<alarm::RecoveryObservationReceipt> persist(const QString &,const QJsonArray &) override;
    DbResult<alarm::RecoveryObservationReceipt> persistGroup(const PowerComm::ForwardWire::Recovery::ValidatedGroup &);
    DbResult<std::optional<alarm::RecoveryObservationStream>> stream(QStringView) override;
    DbResult<QJsonArray> read(QStringView,quint64,int) override;
    DbResult<bool> appendBoundary(const QJsonObject &) override;
    DbResult<std::optional<alarm::RecoveryObservationBoundaryRecord>> boundary(QStringView) override;
    DbResult<QJsonArray> boundaries(QStringView,QStringView,QStringView,int) override;
    DbResult<alarm::ObservationRecoveryOperation> isolate(const QString &,const QString &,const QString &,realtime::UtcInstant,const std::function<bool()> & = {},QString actorId=QStringLiteral("system"),identity::audit::AuditContext audit={}) override;
    DbResult<std::optional<alarm::ObservationRecoveryOperation>> operation(QStringView) override;
    DbResult<alarm::ObservationRecoveryInstallation> install(const QString &,const QString &,const std::function<bool()> &,QString actorId=QStringLiteral("system"),identity::audit::AuditContext audit={}) override;
    DbResult<std::optional<alarm::ObservationRecoveryInstallation>> installation(QStringView) override;
private:
    DbResult<alarm::RecoveryObservationReceipt> persistRecords(const QString &,const QJsonArray &,
        const PowerComm::ForwardWire::Recovery::ValidatedGroup *);
    class Impl;explicit MySqlRecoveryObservationRepository(std::unique_ptr<Impl>);std::unique_ptr<Impl> m_impl;
};
}
