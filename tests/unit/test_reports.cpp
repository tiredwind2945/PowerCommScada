#include "powercommscada/report/Report.h"
#include "powercommscada/project/ReportPackageCodec.h"
#include "powercommscada/project/ProductionPackageParticipants.h"
#include <QTest>
#include <QFile>
#include <QJsonDocument>
using namespace powercommscada;
class ReportsTest:public QObject{Q_OBJECT
private slots:
 void requestBounds(){report::Request r;QJsonObject o{{"schemaVersion",1},{"projectId","p"},{"operationId","op"},{"kind","hourly"},{"fromDate","2024-02-01"},{"throughDate","2024-02-29"},{"pointIds",QJsonArray{"p1"}}};QVERIFY(report::parseRequest(o,&r));o["pointIds"]=QJsonArray{"p1","p1"};QVERIFY(!report::parseRequest(o,&r));o["pointIds"]=QJsonArray{"p1"};o["throughDate"]="2024-03-03";QVERIFY(!report::parseRequest(o,&r));}
 void latestBadAndTolerance(){report::Request r{"p","op","hourly",QDate(2024,2,29),QDate(2024,2,29),{"p1"},5};auto start=report::midnight(r.fromDate);QJsonArray rows;report::Reducer reducer(r,{{"pointId","p1"},{"historyEnabled",true}},QDateTime::fromSecsSinceEpoch(start+3*3600,Qt::UTC),[&](auto row){rows.append(row);return true;});auto value=QJsonObject{{"kind","int64"},{"value","10"}};QVERIFY(reducer.consume({start-60,0,value,{},"s",true}));QVERIFY(reducer.consume({start,1,value,{},"s",false}));QVERIFY(reducer.consume({start+3600-299,0,value,{},"s",false}));QVERIFY(reducer.finish());QCOMPARE(rows.size(),4);QCOMPARE(rows[0].toObject()["status"].toString(),QString("valid"));QCOMPARE(rows[1].toObject()["status"].toString(),QString("badQuality"));QCOMPARE(rows[2].toObject()["status"].toString(),QString("expired"));}
 void precisionAndWeightedMean(){report::Request r{"p","op","statistics",QDate(2024,2,29),QDate(2024,3,1),{"p1"},5};auto start=report::midnight(r.fromDate);QJsonArray rows;report::Reducer reducer(r,{{"pointId","p1"}},QDateTime::fromSecsSinceEpoch(start+2*86400,Qt::UTC),[&](auto row){rows.append(row);return true;});auto sample=[&](qint64 time,QString n){return report::Sample{time,0,{{"kind","uint64"},{"value",n}},{},"same",true};};QVERIFY(reducer.consume(sample(start,"18446744073709551614")));QVERIFY(reducer.consume(sample(start+3600,"18446744073709551615")));QVERIFY(reducer.consume(sample(start+86400,"18446744073709551615")));QVERIFY(reducer.finish());QJsonObject total;for(auto row:rows)if(row.toObject()["date"]=="total")total=row.toObject();QCOMPARE(rows[0].toObject()["evidence"].toObject()["hours"].toArray().size(),24);QCOMPARE(total["validSlots"].toInt(),3);QCOMPARE(total["expectedSlots"].toInt(),48);QCOMPARE(total["mean"].toString(),QString("18446744073709551614.666666666666666667"));QCOMPARE(report::valueText(total["maximum"]),QString("18446744073709551615"));}
 void segmentsAndDiscrete(){report::Request r{"p","op","statistics",QDate(2024,2,29),QDate(2024,2,29),{"p1"},5};auto start=report::midnight(r.fromDate);QJsonArray rows;report::Reducer reducer(r,{{"pointId","p1"}},QDateTime::fromSecsSinceEpoch(start+7200,Qt::UTC),[&](auto row){rows.append(row);return true;});QVERIFY(reducer.consume({start,0,{{"kind","decimal"},{"coefficient","-123"},{"scale",2}},{},"v1",true}));QVERIFY(reducer.consume({start+3600,0,{{"kind","decimal"},{"coefficient","987"},{"scale",2}},{},"v2",true}));QVERIFY(reducer.finish());int totals=0;for(auto row:rows)if(row.toObject()["date"]=="total")++totals;QCOMPARE(totals,2);QCOMPARE(report::valueText(QJsonObject{{"kind","doublePoint"},{"value","indeterminate"}}),QString("indeterminate"));}
 void deferredEvidencePreservesSegmentsExtremaAndQuality(){
  const QDate day(2024,2,29);
  const qint64 start=report::midnight(day);
  for(const QString kind:{QStringLiteral("hourly"),QStringLiteral("statistics")}){
   QJsonArray original,lazy;
   const report::Request request{"p","op",kind,day,day,{"p1"},5};
   const auto generated=QDateTime::fromSecsSinceEpoch(start+7200,Qt::UTC);
   const QJsonObject point{{"pointId","p1"},{"unit","configured-unit"}};
   report::Reducer eager(request,point,generated,[&](auto row){original.append(row);return true;});
   report::Reducer deferred(request,point,generated,[&](auto row){lazy.append(row);return true;});
   const QList<int> offsets{0,60,120,180,3599,3601};
   const QStringList segments{"A","A","B","A","A","A"};
   const QStringList values{"4","2","7","97","3","5"};
   for(qsizetype i=0;i<offsets.size();++i){
    const QJsonObject evidence{{"sequence",QString::number(i+1)},{"unit","historical-unit"}};
    report::Sample sample{start+offsets[i],0,{{"kind","uint64"},{"value",values[i]}},
                          evidence,segments[i],i!=4};
    QVERIFY(eager.consume(sample));
    sample.evidence={};
    sample.acquiredUnit="historical-unit";
    sample.makeAcquiredEvidence=[evidence]{return evidence;};
    QVERIFY(deferred.consume(sample));
   }
   QVERIFY(eager.finish());QVERIFY(deferred.finish());
   QCOMPARE(lazy,original);
   if(kind=="hourly"){
    QCOMPARE(lazy.at(1).toObject()["status"].toString(),QString("badQuality"));
    QCOMPARE(lazy.at(1).toObject()["segment"].toString(),QString("3:A"));
   }else{
    bool found=false;
    for(const auto &value:lazy){const auto row=value.toObject();
     if(row["date"]=="total"&&row["segment"]=="3:A"){
      found=true;QCOMPARE(row["evidence"].toObject()["maximum"].toObject()["sequence"].toString(),QString("4"));
     }}
    QVERIFY(found);
   }
  }
 }
 void missingRetentionAndFuture(){
 report::Request r{"p","op","hourly",QDate(2024,2,29),QDate(2024,2,29),{"p1"},5};auto start=report::midnight(r.fromDate);QJsonArray rows;report::Reducer reducer(r,{{"pointId","p1"},{"historyEnabled",false},{"retainedFrom",QString::number(start+1)}},QDateTime::fromSecsSinceEpoch(start+1800,Qt::UTC),[&](auto row){rows.append(row);return true;});QVERIFY(reducer.finish());QCOMPARE(rows.size(),1);QCOMPARE(rows[0].toObject()["status"].toString(),QString("retainedGap"));
 rows={};r.kind="statistics";report::Reducer empty(r,{{"pointId","p1"},{"historyEnabled",false}},QDateTime::fromSecsSinceEpoch(start+1800,Qt::UTC),[&](auto row){rows.append(row);return true;});QVERIFY(empty.finish());QCOMPARE(rows.size(),2);for(auto v:rows){QCOMPARE(v.toObject()["expectedSlots"].toInt(),1);QCOMPARE(v.toObject()["validSlots"].toInt(),0);}
 }
 void workbookAndRegistry(){auto result=report::workbook({{"schemaVersion",1}},QJsonArray{QJsonObject{{"pointId","p1"},{"name","=1+1 中文"},{"value",QJsonObject{{"kind","uint64"},{"value","18446744073709551615"}}},{"status","valid"}}});QVERIFY(result.startsWith("PK"));QVERIFY(report::workbook({},QJsonArray{QJsonObject{{"name",QString(32768,'x')}}}).isEmpty());auto dest=qEnvironmentVariable("POWERCOMMSCADA_REPORT_TEST_XLSX");if(!dest.isEmpty()){QFile f(dest);QVERIFY(f.open(QIODevice::WriteOnly));QCOMPARE(f.write(result),result.size());}project::PackageParticipantRegistry registry;QString error;QVERIFY2(project::registerProductionPackageParticipants(&registry,&error),qPrintable(error));}
};
QTEST_GUILESS_MAIN(ReportsTest)
#include "test_reports.moc"
