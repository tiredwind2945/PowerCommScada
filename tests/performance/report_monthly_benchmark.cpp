#include "powercommscada/history/HistorySample.h"
#include "powercommscada/persistence/mysql/MySqlReportRepository.h"
#include "powercommscada/report/Report.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QSqlQuery>
#include <QVariant>
#include <chrono>
#include <cstdio>
#include <stdexcept>
#include <type_traits>

using namespace powercommscada;
using namespace persistence::mysql;
using Clock = std::chrono::steady_clock;

namespace {
struct Counter {
    qint64 calls = 0, ns = 0;
    void add(Clock::time_point from) { ++calls; ns += (Clock::now() - from).count(); }
    QJsonObject json() const { return {{"calls",double(calls)},{"milliseconds",double(ns)/1e6}}; }
};
struct Stages { Counter prepare,exec,next,columns,decode,pointJson,consume,write,rows,workbook; } stages;
thread_local bool scanDriver = false;
template<class F> auto measure(Counter &counter, F f) {
    if (!scanDriver) return f();
    const auto start = Clock::now(); auto result = f(); counter.add(start); return result;
}
void require(bool value, const char *message) { if (!value) throw std::runtime_error(message); }
QByteArray hash(QByteArrayView bytes) {return QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex();}
}

// These link-time probes observe only this isolated executable. Qt's buffered
// MySQL exec() includes server execution and result transfer. Qt's conversion
// of returned QVariant values and cross-checks remain in the named residual.
extern "C" bool __real__ZN9QSqlQuery7prepareERK7QString(QSqlQuery *,const QString &);
extern "C" bool __wrap__ZN9QSqlQuery7prepareERK7QString(QSqlQuery *q,const QString &s) {
    return measure(stages.prepare,[&]{return __real__ZN9QSqlQuery7prepareERK7QString(q,s);});
}
extern "C" bool __real__ZN9QSqlQuery4execEv(QSqlQuery *);
extern "C" bool __wrap__ZN9QSqlQuery4execEv(QSqlQuery *q) {
    return measure(stages.exec,[&]{return __real__ZN9QSqlQuery4execEv(q);});
}
extern "C" bool __real__ZN9QSqlQuery4nextEv(QSqlQuery *);
extern "C" bool __wrap__ZN9QSqlQuery4nextEv(QSqlQuery *q) {
    return measure(stages.next,[&]{return __real__ZN9QSqlQuery4nextEv(q);});
}
extern "C" QVariant __real__ZNK9QSqlQuery5valueEi(const QSqlQuery *,int);
extern "C" QVariant __wrap__ZNK9QSqlQuery5valueEi(const QSqlQuery *q,int col) {
    return measure(stages.columns,[&]{return __real__ZNK9QSqlQuery5valueEi(q,col);});
}
extern "C" QJsonObject __real__ZN14powercommscada8realtime14pointStateJsonERKNS0_10PointStateE(const realtime::PointState &);
extern "C" QJsonObject __wrap__ZN14powercommscada8realtime14pointStateJsonERKNS0_10PointStateE(const realtime::PointState &p) {
    return measure(stages.pointJson,[&]{return __real__ZN14powercommscada8realtime14pointStateJsonERKNS0_10PointStateE(p);});
}
extern "C" bool __real__ZN14powercommscada7history18HistorySampleCodec6decodeE14QByteArrayViewPNS0_13HistorySampleEP7QString(QByteArrayView,history::HistorySample *,QString *);
extern "C" bool __wrap__ZN14powercommscada7history18HistorySampleCodec6decodeE14QByteArrayViewPNS0_13HistorySampleEP7QString(QByteArrayView b,history::HistorySample *s,QString *error) {
    return measure(stages.decode,[&]{return __real__ZN14powercommscada7history18HistorySampleCodec6decodeE14QByteArrayViewPNS0_13HistorySampleEP7QString(b,s,error);});
}

namespace {
using Repo = MySqlReportRepository;
template<class T,class=void> struct HasDeferredEvidence : std::false_type {};
template<class T> struct HasDeferredEvidence<T,std::void_t<decltype(T::EvidenceMode::Deferred)>> : std::true_type {};

template<class T,class Consumer,class Checkpoint>
auto scanHourly(T &repo,const report::Request &spec,const QString &point,qint64 cutoff,Consumer consume,Checkpoint checkpoint) {
    const auto noEvents=[](const auto &){return false;};
    if constexpr(HasDeferredEvidence<T>::value)
        return repo.scan(spec,point,cutoff,consume,noEvents,checkpoint,0,T::EvidenceMode::Deferred);
    else
        return repo.scan(spec,point,cutoff,consume,noEvents,checkpoint,0);
}

class Benchmark {
    MySqlProbeConfig config;
    QString label;
    int limitMs;
    int pointCount;
public:
    Benchmark(QString label,int limitMs,int pointCount):label(std::move(label)),limitMs(limitMs),pointCount(pointCount) {
        config.host="127.0.0.1";config.port=qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT");
        config.databaseName=qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
        config.username="root";config.connectOptions="MYSQL_OPT_CONNECT_TIMEOUT=5;MYSQL_OPT_READ_TIMEOUT=60;MYSQL_OPT_WRITE_TIMEOUT=60";
        require(config.databaseName=="powercommscada_reports_monthly" && config.port>0 &&
            qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")==1,"Isolated database required");
        QSqlDatabase db=QSqlDatabase::addDatabase("QMYSQL");db.setHostName(config.host);db.setPort(config.port);db.setDatabaseName(config.databaseName);
        require(db.open(config.username,{}),"open isolated database");
        QSqlQuery q(db);const QString uuid=qEnvironmentVariable("POWERCOMMSCADA_REPORT_BENCH_UUID");
        require(!uuid.isEmpty() && q.exec("SELECT @@server_uuid") && q.next() && q.value(0).toString()==uuid,"isolated server UUID mismatch");
    }
    QJsonObject run() {
        const QDate day(2026,10,1);
        report::Request spec{"report-p","monthly-"+label,"hourly",day,day.addDays(30),{},5};
        for(int i=0;i<pointCount;++i)spec.pointIds.append(QString("scale-%1").arg(i,6,10,QChar('0')));
        auto source=Repo::connect(config,{}), out=Repo::connect(config,{});
        require(bool(source)&&bool(out),"repository connection failed");
        const QString actor="benchmark",project=spec.projectId,op=spec.operationId;
        const auto generated=QDateTime::fromSecsSinceEpoch(report::midnight(day.addDays(31)),Qt::UTC);
        QElapsedTimer total; total.start();
        require(bool(source.value()->beginSnapshot()),"begin RR snapshot");
        auto frozen=source.value()->freeze(spec);require(bool(frozen),"freeze");
        require(frozen.value()["points"].toArray().size()==pointCount,"selected point count");
        require(bool(out.value()->create(spec,actor,frozen.value())),"create report fixture task");
        require(bool(out.value()->transition(project,op,actor,"running")),"start report fixture task");
        QJsonArray all,chunk;
        int chunkIndex=0,pointsFinished=0;
        QString code;
        auto within=[&]{return total.elapsed()<limitMs;};
        auto flush=[&]{
            if(chunk.isEmpty())return true;
            const auto start=Clock::now();
            const auto written=out.value()->append(project,op,actor,chunkIndex++,chunk);
            stages.write.add(start);chunk={};return bool(written);
        };
        auto emitRow=[&](const QJsonObject &row){
            const auto start=Clock::now();all.append(row);chunk.append(row);
            stages.rows.add(start); return within() && (chunk.size()<100 || flush());
        };
        qint64 scanNs=0;
        for(const auto &v:frozen.value()["points"].toArray()){
            const auto point=v.toObject();
            report::Reducer reducer(spec,point,generated,emitRow);
            const auto start=Clock::now();
            scanDriver=true;
            auto result=scanHourly(*source.value(),spec,point["pointId"].toString(),generated.toSecsSinceEpoch(),
                [&](const report::Sample &s){
                    scanDriver=false;
                    const auto at=Clock::now();const bool ok=reducer.consume(s);stages.consume.add(at);
                    scanDriver=true;return ok;
                },within);
            scanDriver=false;
            if(result && within()){
                const auto at=Clock::now();const bool ok=reducer.finish();stages.consume.add(at);
                require(ok || !within(),"reduce/row persistence failed");
            }
            scanNs+=(Clock::now()-start).count();
            if(!result || !within()){code=within()?result.error().diagnosticCode:"REPORT_TIME_BUDGET";break;}
            ++pointsFinished;
            if(pointsFinished==5 || pointsFinished%20==0)
                std::fprintf(stderr,"points=%d elapsed_ms=%lld decode_ms=%.1f sql_exec_ms=%.1f\n",pointsFinished,total.elapsed(),stages.decode.ns/1e6,stages.exec.ns/1e6);
        }
        QByteArray workbook;
        if(code.isEmpty()){
            require(flush(),"final chunk");
            QJsonObject canonical=report::requestJson(spec);canonical["operationId"]="monthly-comparison";
            canonical["frozen"]=frozen.value();canonical["rowCount"]=all.size();canonical["generatedAt"]=generated.toString(Qt::ISODateWithMs);
            const auto start=Clock::now();workbook=report::workbook(canonical,all);stages.workbook.add(start);
            if(workbook.isEmpty()||workbook.size()>report::MaximumFileBytes-4096)code="REPORT_FILE_BUDGET";
            else if(!within())code="REPORT_TIME_BUDGET";
        }
        const auto elapsed=total.elapsed();
        if(code.isEmpty()) {
            require(all.size()==pointCount*744,"unexpected output rows");
            require(source.value()->scannedRows()==pointCount*44640,"unexpected input rows");
        }
        require(bool(out.value()->transition(project,op,actor,code.isEmpty()?"completed":"failed",
            {{"rowCount",code.isEmpty()?all.size():0},{"errorCode",code}})),"persist terminal result");
        const auto wallCommitMs=total.elapsed();
        QCryptographicHash rowsHash(QCryptographicHash::Sha256);
        for(qsizetype i=0;i<all.size();++i) {
            const auto row=all[i].toObject();
            const auto point=i/744, minute=i%744*60;
            const auto value=row["value"].toObject(), evidence=row["evidence"].toObject();
            require(row["pointId"]==spec.pointIds.at(point) && row["status"]=="valid" &&
                value["kind"]=="int64" && value["value"]==QString::number(minute) &&
                evidence["sequence"]==QString::number(point*44640+minute+1),"unexpected hourly value or evidence sequence");
            rowsHash.addData(QJsonDocument(row).toJson(QJsonDocument::Compact));rowsHash.addData(QByteArrayView("\n",1));
        }
        const auto sqlNs=stages.exec.ns+stages.prepare.ns+stages.next.ns+stages.columns.ns;
        QJsonObject metrics{{"sqlPrepare",stages.prepare.json()},{"sqlExecBuffered",stages.exec.json()},{"sqlNext",stages.next.json()},{"sqlColumnValues",stages.columns.json()},
            {"pointJsonDuringScan",stages.pointJson.json()},
            {"decodeAndValidatePayload",stages.decode.json()},{"consumerAndReducerInclusive",stages.consume.json()},
            {"appendRowsToMemory",stages.rows.json()},{"persistChunks",stages.write.json()},{"xlsxGeneration",stages.workbook.json()},
            {"scanAndReducerFinishMs",scanNs/1e6},{"columnConversionsIdentityChecksMergeNormalizeOtherMs",(scanNs-sqlNs-stages.decode.ns-stages.pointJson.ns-stages.consume.ns)/1e6}};
        return {{"schemaVersion",1},{"fixture","repository+reducer+100-row MySQL chunks+XLSX"},{"label",label},{"points",pointCount},
            {"limitMs",limitMs},{"deferredEvidence",HasDeferredEvidence<Repo>::value},{"productionHttpAcceptance",false},{"elapsedMsBeforeTerminalBookkeeping",double(elapsed)},
            {"scannedRows",double(source.value()->scannedRows())},{"scannedBytes",double(source.value()->scannedBytes())},
            {"elapsedMsThroughTerminalCommit",double(wallCommitMs)},{"pointsFinished",pointsFinished},{"emittedRowsIncludingIntermediate",all.size()},
            {"verifiedHourlyValuesAndSourceSequences",all.size()},
            {"terminal",code.isEmpty()?"completed":"failed"},{"code",code},{"stages",metrics},{"resultRowsSha256",QString::fromLatin1(rowsHash.result().toHex())},
            {"workbookBytes",workbook.size()},{"workbookSha256",workbook.isEmpty()?QString{}:QString::fromLatin1(hash(workbook))}};
    }
};
}
int main(int argc,char **argv) {
    QCoreApplication app(argc,argv);
    auto args=app.arguments();
    if(args.size()!=4){std::fprintf(stderr,"Usage: report-monthly-benchmark LABEL LIMIT_MS POINTS\n");return 2;}
    try{
        bool a=false,b=false;const auto limit=args[2].toInt(&a),points=args[3].toInt(&b);
        require(a&&b&&limit>=1000&&limit<=3600000&&points>=1&&points<=100,"invalid budget/point count");
        const auto result=Benchmark(args[1],limit,points).run();
        const auto bytes=QJsonDocument(result).toJson(QJsonDocument::Indented);
        std::fwrite(bytes.data(),1,bytes.size(),stdout);
        return result["terminal"]=="completed"||result["code"]=="REPORT_TIME_BUDGET"?0:1;
    }catch(const std::exception &e){std::fprintf(stderr,"benchmark: %s\n",e.what());return 1;}
}
