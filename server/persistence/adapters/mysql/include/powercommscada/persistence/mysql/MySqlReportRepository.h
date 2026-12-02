#pragma once
#include "powercommscada/report/IReportRepository.h"
#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"
namespace powercommscada::persistence::mysql {
class MySqlReportRepository final:public report::IReportRepository {
public:
 static DbResult<std::unique_ptr<MySqlReportRepository>> connect(const MySqlProbeConfig &,QStringView);
 ~MySqlReportRepository();
 DbResult<QJsonObject> create(const report::Request &,QString,QJsonObject) override;
 DbResult<QJsonObject> task(QString,QString,QString) override;
 DbResult<QJsonArray> list(QString,QString,QString) override;
 DbResult<QJsonArray> rows(QString,QString,QString,int,int) override;
 DbResult<void> transition(QString,QString,QString,QString,QJsonObject={}) override;
 DbResult<void> append(QString,QString,QString,int,QJsonArray) override;
 DbResult<void> audit(QString,QString,QString,QString) override;
 DbResult<void> interrupt() override;
 // One owner-thread RR snapshot for metadata and all selected points.
 DbResult<void> beginSnapshot();
 qint64 scannedRows() const;
 qint64 scannedBytes() const;
 DbResult<QJsonArray> catalogProjects();
 DbResult<QJsonObject> catalog(QString project,QString after,QString search,bool selectedOnly=false);
 DbResult<QJsonObject> freeze(const report::Request &);
 using Consumer=std::function<bool(const report::Sample &)>;
 using EventConsumer=std::function<bool(const QJsonObject &)>;
 enum class EvidenceMode { Materialized, Deferred };
 DbResult<void> scan(const report::Request &,QString point,qint64 cutoff,Consumer,EventConsumer,std::function<bool()> checkpoint,
                     quint32 cutoffNanos=0,EvidenceMode evidenceMode=EvidenceMode::Materialized);
private:class Impl;explicit MySqlReportRepository(std::unique_ptr<Impl>);std::unique_ptr<Impl> m;
};
}
