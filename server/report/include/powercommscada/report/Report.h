#pragma once
#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>
#include <functional>
#include <memory>
namespace powercommscada::report {
constexpr int MaximumPoints=100, MaximumRows=100000, MaximumPage=500;
constexpr qint64 MaximumScanRows=5000000, MaximumScanBytes=2LL*1024*1024*1024, MaximumFileBytes=32*1024*1024;
struct Request {QString projectId,operationId,kind;QDate fromDate,throughDate;QStringList pointIds;int toleranceMinutes=5;};
bool parseRequest(const QJsonObject &,Request *,QString *error=nullptr);
QJsonObject requestJson(const Request &);
qint64 midnight(QDate);
QString localTime(qint64 seconds,quint32 nanos=0);
// Adapter supplies validated original evidence and stable segment identity, ordered by time + source key.
struct Sample {
    qint64 seconds=0;
    quint32 nanos=0;
    QJsonObject value,evidence;
    QString segment;
    bool valid=false;
    // Deferred acquired samples still retain the complete validated point.
    // Only retained hourly representatives and actual extrema need its JSON.
    QString acquiredUnit;
    std::function<QJsonObject()> makeAcquiredEvidence;
    QJsonObject sourceEvidence() const { return makeAcquiredEvidence ? makeAcquiredEvidence() : evidence; }
};
class Reducer {
public:
 Reducer(Request,QJsonObject point,QDateTime generated,std::function<bool(const QJsonObject &)> emitRow);
 ~Reducer();
 bool consume(const Sample &);
 bool finish();
private:struct Impl;std::unique_ptr<Impl> m;
};
QByteArray workbook(const QJsonObject &task,const QJsonArray &rows,QString *error=nullptr);
QString valueText(const QJsonValue &);
}
