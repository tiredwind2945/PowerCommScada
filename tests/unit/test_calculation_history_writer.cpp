#include "powercommscada/app/CalculationHistoryWriter.h"
#include <QJsonArray>
#include <QSignalSpy>
#include <QTest>
#include <QMutexLocker>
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
  QTRY_VERIFY(attempted.load()>=1);QTest::qWait(20);QCOMPARE(second.load(),0);ready=true;
  QTRY_COMPARE_WITH_TIMEOUT(second.load(),1,3000);
  {QMutexLocker lock(&mutex);QCOMPARE(delivered.size(),2);QCOMPARE(delivered[0],first);QCOMPARE(delivered[1],next);}
  QCOMPARE(writer.rejectedCount(),quint64(0));QTRY_VERIFY(writer.healthy());writer.stop();
 }
};
QTEST_GUILESS_MAIN(CalculationHistoryWriterTest)
#include "test_calculation_history_writer.moc"
