#pragma once
#include "Report.h"
#include "powercommscada/persistence/DbContracts.h"
namespace powercommscada::report {
class IReportRepository {
public:
 virtual ~IReportRepository()=default;
 virtual persistence::DbResult<QJsonObject> create(const Request &,QString actor,QJsonObject frozen)=0;
 virtual persistence::DbResult<QJsonObject> task(QString project,QString operation,QString actor)=0;
 virtual persistence::DbResult<QJsonArray> list(QString project,QString actor,QString after)=0;
 virtual persistence::DbResult<QJsonArray> rows(QString project,QString operation,QString actor,int offset,int limit)=0;
 virtual persistence::DbResult<void> transition(QString project,QString operation,QString actor,QString state,QJsonObject details={})=0;
 virtual persistence::DbResult<void> append(QString project,QString operation,QString actor,int index,QJsonArray)=0;
 virtual persistence::DbResult<void> audit(QString project,QString operation,QString actor,QString action)=0;
 virtual persistence::DbResult<void> interrupt()=0;
};
}
