#include "powercommscada/app/CalculationHistoryWriter.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QTest>
#include <QMutexLocker>
#include <QDeadlineTimer>
#include <QThread>
#include <QEvent>
#include <atomic>
using namespace powercommscada;
namespace {
QJsonObject sample(QString sequence,QString project="project"){
 return {{"schemaVersion",1},{"sourceKind","calculated"},{"projectId",project},{"configRevision","revision"},{"pointId","output"},
  {"definitionSha256",QString(64,'a')},{"executionId","execution"},{"sequence",sequence},{"availability","current"},
  {"value",QJsonObject{{"kind","int64"},{"value","9007199254740993"}}},
  {"quality",QJsonObject{{"validity","good"},{"freshness","fresh"},{"test",false},{"substituted",false},{"raw",QJsonValue::Null}}},
  {"sourceTime",QJsonValue::Null},{"calculatedAt",QJsonObject{{"seconds","124"},{"nanos",123}}},
  {"dependencies",QJsonArray{"input"}},{"evidence",QJsonArray{}},{"errorCode",""}};
}
}
class CalculationHistoryWriterTest:public QObject{
 Q_OBJECT
private slots:
 void adjacentOwnerTurnsKeepTheFirstSampleChargedUntilDispatch(){
  std::atomic_int writes=0;
  app::CalculationHistoryWriter writer({}, {},nullptr,[&](const QJsonObject &value){
   if(value["sequence"].toString().toInt()!=writes+1)
    return persistence::DbResult<void>::failure({persistence::DbErrorCode::Conflict,{},"ORDER",false});
   ++writes;
   return persistence::DbResult<void>::success();
  });
  QVERIFY(writer.submit(sample("1")));
  QCoreApplication::sendPostedEvents(&writer,QEvent::MetaCall);
  QCOMPARE(writer.statistics()["ramPending"].toString(),QString("1"));
  QCOMPARE(writes.load(),0);
  for(int i=2;i<=app::CalculationHistoryWriter::MaximumBatch;++i)
   QVERIFY(writer.submit(sample(QString::number(i))));
  // Reaching 32 bypasses the timer even when the event loop is not running.
  QCoreApplication::sendPostedEvents(&writer,QEvent::MetaCall);
  QDeadlineTimer deadline(3000);
  while(writes.load()<32&&!deadline.hasExpired())QThread::msleep(1);
  QCOMPARE(writes.load(),32);
  QTRY_COMPARE(writer.statistics()["retired"].toString(),QString("32"));
  QVERIFY(writer.submit(sample("33")));
  QTRY_COMPARE_WITH_TIMEOUT(writer.statistics()["retired"].toString(),QString("33"),1000);
  QCOMPARE(writer.rejectedCount(),quint64(0));
  writer.stop();
 }
 void permanentRetentionGapDoesNotBlockAnotherProject(){
  std::atomic_int committed=0;app::CalculationHistoryWriter writer({}, {},nullptr,[&](const QJsonObject &value){
   if(value["projectId"]==QJsonValue("old-project"))return persistence::DbResult<void>::failure({persistence::DbErrorCode::Conflict,{},"HISTORY_RETAINED_INPUT_GAP",false});
   ++committed;return persistence::DbResult<void>::success();
  });
  QSignalSpy rejected(&writer,&app::CalculationHistoryWriter::sampleRejected);
  QVERIFY(writer.submit(sample("1","old-project")));QVERIFY(writer.submit(sample("2","new-project")));
  QTRY_COMPARE(committed.load(),1);QTRY_COMPARE(rejected.size(),1);
  QCOMPARE(writer.rejectedCount(),quint64(1));QVERIFY(!writer.healthy());
  QCOMPARE(writer.lastFailureCode(),QString("HISTORY_RETAINED_INPUT_GAP"));
  QCOMPARE(rejected[0][0].toString(),QString("old-project"));writer.stop();
 }
 void transientAndUnknownOutcomesRetainExactHeadAndOrder(){
  std::atomic_bool ready=false;std::atomic_int attempted=0,second=0;QMutex mutex;QVector<QJsonObject> delivered;
  app::CalculationHistoryWriter writer({}, {},nullptr,[&](const QJsonObject &value){
   if(value["sequence"]==QJsonValue("1")){
    if(!ready){++attempted;return persistence::DbResult<void>::failure({persistence::DbErrorCode::CommitResultUnknown,{},"HISTORY_COMMIT_UNKNOWN",false});}
    ++attempted;
   }else ++second;
   {QMutexLocker lock(&mutex);delivered.append(value);}return persistence::DbResult<void>::success();
  });
  const auto first=sample("1"),next=sample("2");QVERIFY(writer.submit(first));QVERIFY(writer.submit(next));
  QTRY_VERIFY(attempted.load()>=1);QTest::qWait(20);QCOMPARE(second.load(),0);
  // Unknown durability must retain the entire charged prefix, including
  // the sample that was attempted, until its retry is confirmed.
  const auto blocked=writer.statistics();
  QCOMPARE(blocked["ramPending"].toString(),QString("2"));
  QCOMPARE(blocked["ramBytes"].toString(),QString::number(QJsonDocument(first).toJson(QJsonDocument::Compact).size()
      +QJsonDocument(next).toJson(QJsonDocument::Compact).size()));
  QCOMPARE(blocked["durablyAccepted"].toString(),QString("0"));
  QCOMPARE(blocked["retired"].toString(),QString("0"));
  ready=true;
  QTRY_COMPARE_WITH_TIMEOUT(second.load(),1,3000);
  {QMutexLocker lock(&mutex);QCOMPARE(delivered.size(),2);QCOMPARE(delivered[0],first);QCOMPARE(delivered[1],next);}
  QCOMPARE(writer.rejectedCount(),quint64(0));
  // Delivery recovers, but evidence of an unknown/failed commit remains visible.
  QVERIFY(!writer.healthy());QVERIFY(writer.statistics()["failedCycles"].toString().toULongLong()>0);
  QTRY_COMPARE(writer.statistics()["retired"].toString(),QString("2"));
  QCOMPARE(writer.statistics()["durablyAccepted"].toString(),QString("2"));
  QCOMPARE(writer.statistics()["ramBytes"].toString(),QString("0"));writer.stop();
 }
 void oneOwnerTurnUsesBoundedFifoBatchesAndKeepsEveryIntermediateValue(){
  QMutex mutex;QVector<QJsonObject> delivered;QVector<QJsonObject> offered;
  qsizetype totalBytes=0,firstBatchBytes=0;
  app::CalculationHistoryWriter writer({}, {},nullptr,[&](const QJsonObject &value){
   QMutexLocker lock(&mutex);delivered.append(value);return persistence::DbResult<void>::success();
  });
  for(int i=1;i<=96;++i){
   auto value=sample(QString::number(i));
   value["value"]=QJsonObject{{"kind","int64"},{"value",QString::number(i%2)}};
   if(i%7==0){auto quality=value["quality"].toObject();quality["validity"]="bad";value["quality"]=quality;}
   totalBytes+=QJsonDocument(value).toJson(QJsonDocument::Compact).size();
   if(i==app::CalculationHistoryWriter::MaximumBatch)firstBatchBytes=totalBytes;
   offered.append(value);QVERIFY(writer.submit(value));
  }
  {QMutexLocker lock(&mutex);QVERIFY(delivered.isEmpty());}
  QCOMPARE(writer.statistics()["ramBytes"].toString(),QString::number(totalBytes));
  QCoreApplication::sendPostedEvents(&writer,QEvent::MetaCall);
  QDeadlineTimer deadline(3000);
  while(writer.statistics()["retired"].toString()!=QString("32")&&!deadline.hasExpired())QThread::msleep(1);
  QCOMPARE(writer.statistics()["retired"].toString(),QString("32"));
  QCOMPARE(writer.statistics()["ramPending"].toString(),QString("64"));
  QCOMPARE(writer.statistics()["ramBytes"].toString(),QString::number(totalBytes-firstBatchBytes));
  QTRY_COMPARE(writer.statistics()["retired"].toString(),QString("96"));
  {QMutexLocker lock(&mutex);QCOMPARE(delivered,offered);}
  QCOMPARE(writer.statistics()["accepted"].toString(),QString("96"));
  QCOMPARE(writer.statistics()["ramPending"].toString(),QString("0"));
  QCOMPARE(writer.statistics()["ramBytes"].toString(),QString("0"));
  QCOMPARE(writer.statistics()["failedCycles"].toString(),QString("0"));QVERIFY(writer.healthy());writer.stop();
 }
 void originalRamCapacityRejectsExplicitlyAndPreservesAcceptedPrefix(){
  std::atomic_int written=0;
  app::CalculationHistoryWriter writer({}, {},nullptr,[&](const QJsonObject &){++written;return persistence::DbResult<void>::success();});
  for(int i=1;i<=app::CalculationHistoryWriter::MaximumRecords;++i){
   QVERIFY(writer.submit(sample(QString::number(i))));
   QCOMPARE(writer.pointAckPressure(false),i>=128);
   QCOMPARE(writer.pointAckPressure(true),i>64);
  }
  QVERIFY(!writer.submit(sample("257")));
  QCOMPARE(writer.statistics()["ramPending"].toString(),QString("256"));
  QCOMPARE(writer.statistics()["accepted"].toString(),QString("256"));
  QCOMPARE(writer.rejectedCount(),quint64(1));QVERIFY(!writer.healthy());
  QTRY_COMPARE(written.load(),256);
  QTRY_COMPARE(writer.statistics()["retired"].toString(),QString("256"));
  QVERIFY(!writer.pointAckPressure(true));
  QCOMPARE(writer.lastFailureCode(),QString("CALCULATED_HISTORY_RAM_CAPACITY"));writer.stop();
 }
};
QTEST_GUILESS_MAIN(CalculationHistoryWriterTest)
#include "test_calculation_history_writer.moc"
