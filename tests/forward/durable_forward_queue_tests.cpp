#include "infrastructure/durableforwardqueue.h"
#include "runtime/forwardruntimehost.h"
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QUuid>
#include <QTemporaryDir>
#include <QtTest>
#include <limits>

using namespace PowerCommForwarder;
using namespace PowerComm::App;
namespace {
const QString scope=QString(64,'a'), other=QString(64,'b');
class Endpoint final:public IProtocolEndpoint {
public:
    explicit Endpoint(ChannelId id):m_id(id){}
    ChannelId channelId()const override{return m_id;}
    EndpointCapabilities capabilities()const override{return {true,false,false,false,1,true};}
    AppStatus start()override{publishState(ChannelState::Running);return AppStatus::success();}
    AppStatus stop()override{publishState(ChannelState::Stopped);return AppStatus::success();}
    AppStatus submit(const EndpointRequest &r)override {
        requests.append(r);
        publishRequestFinished(r.id,{},EffectCertainty::EffectObserved,CompletionEvidence::LocalModelUpdated);
        return AppStatus::success();
    }
    void cancel(RequestId)override{}
    void input(double value) {
        EndpointDataEvent e;e.channelId=m_id;e.generation=generation();e.address=Iec104Address{1,13};
        e.value=value;e.quality.validity=Validity::Good;e.receiveTimestamp.absoluteUtc=QDateTime::currentDateTimeUtc();
        emit dataReceived(e);
    }
    void active(){Timestamp t;t.absoluteUtc=QDateTime::currentDateTimeUtc();
        emit operationalEventOccurred({m_id,generation(),t,Iec104SessionEvent{1,"test",Iec104SessionState::Active}});}
    QVector<EndpointRequest> requests;ChannelId m_id;
};
class Factory final:public EndpointFactory {
public:
    QHash<QString,Endpoint*> endpoints;
    AppResult<std::unique_ptr<IProtocolEndpoint>> create(const ChannelDefinition &c,const QVector<PointBinding>&,const ResolvedProjectResources&)override {
        auto p=std::make_unique<Endpoint>(c.id);endpoints[c.id.value]=p.get();
        return AppResult<std::unique_ptr<IProtocolEndpoint>>::success(std::move(p));
    }
};
ProjectModel project() {
    ProjectModel p;p.channelFailurePolicy=ChannelFailurePolicy::IsolateChannel;
    PointDefinition point;point.id={"p"};point.name="point";point.kind=PointKind::Measurement;point.valueType=ValueType::Real;p.points={point};
    ChannelDefinition input;input.id={"in"};input.name="input";Iec104ClientConfig client;client.remoteAddress="127.0.0.1";input.config=client;
    ChannelDefinition output;output.id={"out"};output.name="output";output.role=ChannelRole::Server;Iec104ServerConfig server;server.listenAddress="127.0.0.1";server.port=34239;output.config=server;p.channels={input,output};
    PointBinding i;i.id={"bi"};i.pointId={"p"};i.channelId={"in"};i.address=Iec104Address{1,13};
    PointBinding o;o.id={"bo"};o.pointId={"p"};o.channelId={"out"};o.mode=BindingMode::DataOutput;o.address=Iec104Address{101,13};p.bindings={i,o};
    MappingGroupDefinition group;group.id={"g"};group.name="group";p.mappingGroups={group};
    ForwardRule rule;rule.id={"r"};rule.sourceChannelId={"in"};rule.targetChannelId={"out"};rule.mappingGroupId={"g"};rule.sendPolicy.durable=true;
    rule.sendPolicy.mode=ForwardSendMode::EveryUpdate;p.forwardRules={rule};return p;
}
QJsonObject payload(double value) {
    PublishRequest request; request.bindingId={"bo"}; request.forwardRuleId=ForwardRuleId{"r"}; request.value=value;
    request.propagation={{1},0,{"in"},{"bi"},1}; return ForwardReplay::encode(request);
}
bool sql(const QString &path, const QString &statement) {
    const auto connection="queue-fixture-"+QUuid::createUuid().toString(QUuid::WithoutBraces);
    auto db=QSqlDatabase::addDatabase("QSQLITE",connection);db.setDatabaseName(path);bool okay=db.open();
    if(okay){QSqlQuery q(db);okay=q.exec(statement);}db.close();db={};QSqlDatabase::removeDatabase(connection);return okay;
}
QVariant scalar(const QString &path, const QString &statement) {
    const auto connection="queue-scalar-"+QUuid::createUuid().toString(QUuid::WithoutBraces);
    auto db=QSqlDatabase::addDatabase("QSQLITE",connection); db.setDatabaseName(path); QVariant result;
    if(db.open()){QSqlQuery q(db);if(q.exec(statement)&&q.next())result=q.value(0);}
    db.close();db={};QSqlDatabase::removeDatabase(connection);return result;
}
}
class Tests:public QObject {
    Q_OBJECT
private slots:
    void capacityAndExactHead() {
        QTemporaryDir dir;DurableForwardQueue q({3,2,1024});QString error;QVERIFY(q.open(dir.filePath("queue.db"),&error));
        QVERIFY(q.append(scope,"x",{{"n",1}},&error));QVERIFY(q.append(scope,"x",{{"n",2}},&error));
        QVERIFY(!q.append(scope,"x",{{"n",3}},&error));QVERIFY(q.append(scope,"y",{{"n",3}},&error));
        QVERIFY(!q.append(other,"z",{{"n",4}},&error));auto heads=q.heads(scope);QCOMPARE(heads.size(),2);
        QVERIFY(!q.complete(scope,"x","2","localModelUpdated",&error));
        QVERIFY(!q.complete(scope,"x","1","received",&error));QCOMPARE(q.status(scope).value("count").toString(),"3");
        QVERIFY(q.complete(scope,"x","1","localModelUpdated",&error));
        QCOMPARE(q.heads(scope).at(0).toObject().value("payload").toObject().value("n").toInt(),2);
        QVERIFY(!q.complete(other,"x","2","protocolConfirmed",&error));
        QCOMPARE(q.status(scope).value("lastCompletion").toObject().value("evidence").toString(),"localModelUpdated");
    }
    void reopenAndConfigurationIsolation() {
        QTemporaryDir dir;QString error;
        {DurableForwardQueue q;QVERIFY(q.open(dir.filePath("queue.db"),&error));QVERIFY(q.append(scope,"x",{{"n",1}},&error));QVERIFY(q.append(other,"x",{{"n",2}},&error));}
        DurableForwardQueue q;QVERIFY(q.open(dir.filePath("queue.db"),&error));QCOMPARE(q.heads(scope).size(),1);
        QCOMPARE(q.status(scope).value("activeCount").toString(),"1");QCOMPARE(q.status(scope).value("quarantinedCount").toString(),"1");
        QVERIFY(q.complete(scope,"x",q.heads(scope).at(0).toObject().value("id").toString(),"protocolConfirmed",&error));
        QCOMPARE(q.status(other).value("count").toString(),"1");
    }
    void codecRetainsPrecisionAndRejectsMismatch() {
        auto p=project();p.points[0].valueType=ValueType::Integer;
        PublishRequest request;request.bindingId={"bo"};request.address=p.bindings[1].address;request.forwardRuleId=ForwardRuleId{"r"};
        request.value=std::numeric_limits<qint64>::max();request.quality.validity=Validity::Bad;request.quality.blocked=true;
        request.quality.protocolRawCode=QByteArray::fromHex("f1ff");Timestamp t;t.absoluteUtc=QDateTime::currentDateTimeUtc();t.quality.clockNotSynchronized=true;request.sourceTimestamp=t;
        request.propagation={{std::numeric_limits<quint64>::max()},3,{"in"},{"bi"},std::numeric_limits<quint64>::max()};
        auto payload=ForwardReplay::encode(request);PublishRequest restored;QVERIFY(ForwardReplay::decode(payload,p,"out",&restored));
        QCOMPARE(std::get<qint64>(restored.value),std::numeric_limits<qint64>::max());QVERIFY(restored.quality==request.quality);
        QVERIFY(restored.sourceTimestamp==request.sourceTimestamp);QCOMPARE(restored.propagation.originGeneration,std::numeric_limits<quint64>::max());
        QVERIFY(!ForwardReplay::decode(payload,p,"other",&restored));p.forwardRules[0].sendPolicy.durable=false;QVERIFY(!ForwardReplay::decode(payload,p,"out",&restored));
        p.forwardRules[0].sendPolicy.durable=true;payload["data"]=payload.value("data").toString()+"invalid";QVERIFY(!ForwardReplay::decode(payload,p,"out",&restored));
    }
    void corruptionAndFutureVersionFailClosed() {
        QTemporaryDir dir;QString error;
        {DurableForwardQueue q;QVERIFY(q.open(dir.filePath("queue.db"),&error));QVERIFY(q.append(scope,"x",{{"n",1}},&error));}
        auto db=QSqlDatabase::addDatabase("QSQLITE","tamper");db.setDatabaseName(dir.filePath("queue.db"));QVERIFY(db.open());
        {QSqlQuery query(db);QVERIFY(query.exec("UPDATE requests SET payload='{}'"));}
        db.close();db={};QSqlDatabase::removeDatabase("tamper");
        {DurableForwardQueue q;QVERIFY(q.open(dir.filePath("queue.db"),&error));QVERIFY(!q.heads(scope).at(0).toObject().value("valid").toBool());QCOMPARE(q.status(scope).value("count").toString(),"1");}
        db=QSqlDatabase::addDatabase("QSQLITE","tamper");db.setDatabaseName(dir.filePath("queue.db"));QVERIFY(db.open());
        {QSqlQuery query(db);QVERIFY(query.exec("PRAGMA user_version=99"));}db.close();db={};QSqlDatabase::removeDatabase("tamper");
        DurableForwardQueue q;QVERIFY(!q.open(dir.filePath("queue.db"),&error));
    }
    void persistedReplayWaitsForActiveSessionAndKeepsOrder() {
        QTemporaryDir dir;QString error;auto queue=std::make_shared<DurableForwardQueue>();QVERIFY(queue->open(dir.filePath("queue.db"),&error));
        auto bytes=ProjectModelJsonCodec::encode(project());QVERIFY(bytes);QString savedScope;
        {
            auto factory=std::make_shared<Factory>();ForwardRuntimeHost host;host.setForwardQueue(queue);QVERIFY(host.load(bytes.value(),factory));QVERIFY(host.start());
            QTRY_COMPARE(host.runtime().state(),ProjectRuntimeState::Running);
            for(int n=1;n<=3;++n) {auto input=factory->endpoints.value("in");QMetaObject::invokeMethod(input,[input,n]{input->input(n);},Qt::QueuedConnection);}
            QTRY_COMPARE(queue->status().value("count").toString(),"3");savedScope=host.forwardQueueStatus().value("activeScope").toString();
            QCOMPARE(host.forwardQueueStatus().value("inFlight").toInt(),0);QVERIFY(host.stop());QTRY_COMPARE(host.runtime().state(),ProjectRuntimeState::Stopped);
        }
        auto factory=std::make_shared<Factory>();ForwardRuntimeHost host;host.setForwardQueue(queue);QVERIFY(host.load(bytes.value(),factory));QVERIFY(host.start());QTRY_COMPARE(host.runtime().state(),ProjectRuntimeState::Running);
        QCOMPARE(host.forwardQueueStatus().value("activeScope").toString(),savedScope);
        auto output=factory->endpoints.value("out");QMetaObject::invokeMethod(output,[output]{output->active();},Qt::QueuedConnection);
        QTRY_COMPARE(queue->status(savedScope).value("count").toString(),"0");
        QCOMPARE(output->requests.size(),4);for(int n=0;n<3;++n)QCOMPARE(std::get<double>(std::get<PublishRequest>(output->requests[n].payload).value),double(n+1));
        const auto &invalidation=std::get<PublishRequest>(output->requests[3].payload);
        QCOMPARE(invalidation.quality.validity,Validity::Bad);QVERIFY(invalidation.quality.oldData && invalidation.quality.failure);
        QCOMPARE(queue->status(savedScope).value("lastCompletion").toObject().value("evidence").toString(),"localModelUpdated");
        QVERIFY(host.stop());QTRY_COMPARE(host.runtime().state(),ProjectRuntimeState::Stopped);
    }
    void confirmationWriteFailureRetainsHeadAndBoundsRetry() {
        QTemporaryDir dir;QString error;auto queue=std::make_shared<DurableForwardQueue>();QVERIFY(queue->open(dir.filePath("queue.db"),&error));
        auto bytes=ProjectModelJsonCodec::encode(project());QVERIFY(bytes);auto factory=std::make_shared<Factory>();
        ForwardRuntimeHost host;host.setForwardQueue(queue);QVERIFY(host.load(bytes.value(),factory));QVERIFY(host.start());
        QTRY_COMPARE(host.runtime().state(),ProjectRuntimeState::Running);
        auto input=factory->endpoints.value("in");QMetaObject::invokeMethod(input,[input]{input->input(42);},Qt::QueuedConnection);
        QTRY_COMPARE(queue->status().value("count").toString(),"1");
        auto blocker=QSqlDatabase::addDatabase("QSQLITE","outbox-blocker");blocker.setDatabaseName(dir.filePath("queue.db"));QVERIFY(blocker.open());
        {QSqlQuery lock(blocker);QVERIFY(lock.exec("BEGIN IMMEDIATE"));}
        auto output=factory->endpoints.value("out");QMetaObject::invokeMethod(output,[output]{output->active();},Qt::QueuedConnection);
        QTRY_VERIFY(!queue->status().value("lastError").isNull());
        auto state=host.forwardQueueStatus();QCOMPARE(state.value("count").toString(),"1");QVERIFY(state.value("lastCompletion").isNull());
        const auto target=state.value("targets").toArray().at(0).toObject();QCOMPARE(target.value("attempts").toInt(),0);
        QVERIFY(target.value("retryInMs").toInteger()>=0 && target.value("retryInMs").toInteger()<=1000);
        {QSqlQuery lock(blocker);QVERIFY(lock.exec("ROLLBACK"));}blocker.close();blocker={};QSqlDatabase::removeDatabase("outbox-blocker");
        QTRY_COMPARE(queue->status().value("count").toString(),"0");QVERIFY(output->requests.size()>=2);
        QVERIFY(host.stop());QTRY_COMPARE(host.runtime().state(),ProjectRuntimeState::Stopped);
    }
    void declaredVersionOneWithInvalidStructureIsRejected() {
        const QStringList requestSchemas{
            QString{},
            "CREATE TABLE requests(id INTEGER,scope TEXT NOT NULL,channel TEXT NOT NULL,payload TEXT NOT NULL,"
                "sha256 TEXT NOT NULL,bytes INTEGER NOT NULL,stored_at TEXT NOT NULL,attempts INTEGER NOT NULL,"
                "last_error TEXT NOT NULL,PRIMARY KEY(id,scope))",
            "CREATE TABLE requests(id INTEGER,scope TEXT NOT NULL,channel TEXT NOT NULL,payload TEXT NOT NULL,"
                "sha256 TEXT NOT NULL,bytes INTEGER NOT NULL,stored_at TEXT NOT NULL,attempts INTEGER NOT NULL,"
                "last_error TEXT NOT NULL,extra TEXT NOT NULL,PRIMARY KEY(id,extra))"};
        for(const auto &requestSchema:requestSchemas) {
            QTemporaryDir dir;auto db=QSqlDatabase::addDatabase("QSQLITE","broken-outbox");db.setDatabaseName(dir.filePath("broken.db"));QVERIFY(db.open());
            {QSqlQuery q(db);QVERIFY(q.exec("CREATE TABLE meta(key TEXT PRIMARY KEY,value TEXT NOT NULL)"));
                if(!requestSchema.isEmpty())QVERIFY(q.exec(requestSchema));QVERIFY(q.exec("PRAGMA user_version=1"));}
            db.close();db={};QSqlDatabase::removeDatabase("broken-outbox");DurableForwardQueue q;QString error;
            QVERIFY(!q.open(dir.filePath("broken.db"),&error));QVERIFY(!q.status().value("ready").toBool());
        }
    }
    void scopeExportWatermarksAndOldScopeDispositionAreExact() {
        QTemporaryDir dir; DurableForwardQueue q; QString error; const auto path=dir.filePath("queue.db"); QVERIFY(q.open(path,&error));
        QVERIFY(q.append(scope,"x",payload(1),&error)); QVERIFY(q.append(other,"y",payload(2),&error));
        QCOMPARE(q.scopeIds().data.value("scopes").toArray(), QJsonArray({scope, other}));
        const auto listed=q.scopes(scope,0,1); QVERIFY(listed.ok()); QCOMPARE(listed.data.value("total").toInt(),2);
        const auto active=listed.data.value("items").toArray().first().toObject(); QVERIFY(active.value("active").toBool());
        const auto exported=q.records(other,"0",1); QVERIFY(exported.ok()); const auto row=exported.data.value("items").toArray().first().toObject();
        QCOMPARE(QJsonDocument::fromJson(QByteArray::fromBase64(row.value("payloadBase64").toString().toLatin1())).object(),payload(2));
        QVERIFY(row.value("valid").toBool()); QVERIFY(row.value("head").toBool()); QVERIFY(!row.value("isolated").toBool());
        const auto watermark=exported.data.value("contentWatermark").toString();
        QCOMPARE(q.dispose("discardScope",other,{},watermark,QString(257,'x'),"long-reason",{scope,{}}).status,400);
        QCOMPARE(q.dispose("discardScope",scope,{},active.value("contentWatermark").toString(),"operator reviewed export","active",{scope,{}}).code,QString("ACTIVE_SCOPE_PROTECTED"));
        QVERIFY(q.append(other,"y",payload(3),&error));
        QCOMPARE(q.dispose("discardScope",other,{},watermark,"reviewed","stale",{scope,{}}).code,QString("QUEUE_CONTENT_CONFLICT"));
        const auto current=q.records(other).data; const auto token=current.value("contentWatermark").toString();
        const auto id=current.value("items").toArray().first().toObject().value("id").toString();
        QCOMPARE(q.dispose("discardScope",other,{},token,"reviewed","busy",{scope,{id}}).code,QString("QUEUE_IN_FLIGHT"));
        const auto disposed=q.dispose("discardScope",other,{},token,"export reviewed; approved discard","trace-1",{scope,{}}); QVERIFY(disposed.ok());
        QCOMPARE(disposed.data.value("remainingCount").toString(),QString("0")); QCOMPARE(q.status(scope).value("count").toString(),QString("1"));
        const auto history=q.dispositions(); QVERIFY(history.ok()); const auto audit=history.data.value("items").toArray().first().toObject();
        QCOMPARE(audit.value("records").toString(),QString("2")); QCOMPARE(audit.value("actor").toString(),QString("single-admin-token"));
        QCOMPARE(audit.value("reason").toString(),QString("export reviewed; approved discard")); QCOMPARE(audit.value("traceId").toString(),QString("trace-1"));
        QCOMPARE(q.status().value("lastDisposition").toObject(),audit);
        QCOMPARE(q.scopes(scope,-1).status,400); QCOMPARE(q.records(other,"-1").status,400); QCOMPARE(q.dispositions(0,101).status,400);
    }
    void badHeadQuarantineKeepsBytesCapacityAndFifoButNeverIsolatesHealthyOrInFlightHead() {
        QTemporaryDir dir; DurableForwardQueue q({3,2,4096}); QString error; QVERIFY(q.open(dir.filePath("queue.db"),&error));
        QVERIFY(q.append(scope,"x",{{"broken",true}},&error)); QVERIFY(q.append(scope,"x",payload(2),&error));
        auto page=q.records(scope).data; const auto first=page.value("items").toArray().first().toObject().value("id").toString();
        QCOMPARE(q.dispose("quarantineHead",scope,"x",page.value("contentWatermark").toString(),"bad header reviewed","inflight",{scope,{first}}).code,QString("QUEUE_IN_FLIGHT"));
        const auto before=q.status(scope); const auto isolated=q.dispose("quarantineHead",scope,"x",page.value("contentWatermark").toString(),"bad header reviewed","isolate",{scope,{}});
        QVERIFY(isolated.ok()); QCOMPARE(q.status(scope).value("count"),before.value("count")); QCOMPARE(q.status(scope).value("bytes"),before.value("bytes"));
        QCOMPARE(q.status(scope).value("isolatedCount").toString(),QString("1"));
        QCOMPARE(q.heads(scope).first().toObject().value("payload").toObject(),payload(2));
        QVERIFY(!q.complete(scope,"x",first,"protocolConfirmed",&error)); QVERIFY(!q.append(scope,"x",payload(3),&error));
        page=q.records(scope).data; QVERIFY(page.value("items").toArray().first().toObject().value("isolated").toBool());
        QCOMPARE(q.dispose("quarantineHead",scope,"x",page.value("contentWatermark").toString(),"healthy must remain","healthy",{scope,{}}).code,QString("QUEUE_HEAD_VALID"));
        QCOMPARE(q.dispositions().data.value("total").toInt(),1);
        QVERIFY(q.complete(scope,"x",q.heads(scope).first().toObject().value("id").toString(),"protocolConfirmed",&error));
        QCOMPARE(q.status().value("count").toString(),QString("1")); QCOMPARE(q.heads(scope).size(),0);
        QCOMPARE(q.scopeIds().data.value("scopes").toArray(), QJsonArray({scope}));
    }
    void failedDispositionAuditRollsBackDeleteAndQuarantineAndAllowsSameWatermarkRetry() {
        QTemporaryDir dir; DurableForwardQueue q; QString error; const auto path=dir.filePath("queue.db"); QVERIFY(q.open(path,&error));
        QVERIFY(q.append(other,"x",{{"broken",true}},&error)); const auto token=q.records(other).data.value("contentWatermark").toString();
        QVERIFY(sql(path,"CREATE TRIGGER fail_audit BEFORE INSERT ON dispositions BEGIN SELECT RAISE(ABORT,'injected'); END"));
        QCOMPARE(q.dispose("quarantineHead",other,"x",token,"bad head exported","failure",{scope,{}}).status,503);
        QCOMPARE(q.status().value("isolatedCount").toString(),QString("0"));
        QCOMPARE(q.dispose("discardScope",other,{},token,"old scope exported","failure",{scope,{}}).status,503);
        QCOMPARE(q.status().value("count").toString(),QString("1")); QCOMPARE(q.records(other).data.value("contentWatermark").toString(),token);
        QCOMPARE(q.dispositions().data.value("total").toInt(),0); QVERIFY(sql(path,"DROP TRIGGER fail_audit"));
        QVERIFY(q.dispose("discardScope",other,{},token,"old scope exported","retry",{scope,{}}).ok());
        QCOMPARE(q.status().value("count").toString(),QString("0")); QCOMPARE(q.dispositions().data.value("total").toInt(),1);
    }
    void completeMinimumEnvelopeRequiresQualityTimestampAndPropagationWithoutCheckingProjectReferences() {
        QTemporaryDir dir; DurableForwardQueue q; QString error; QVERIFY(q.open(dir.filePath("queue.db"),&error));
        auto good = payload(1); auto bytes = QByteArray::fromBase64(good.value("data").toString().toLatin1());
        QList<QByteArray> corrupt{bytes.left(17), bytes.left(bytes.size()-1), bytes + 'x'};
        auto invalidQuality = bytes; invalidQuality.replace(16,4,QByteArray::fromHex("00000063")); corrupt.append(invalidQuality);
        for (int index=0; index<corrupt.size(); ++index) {
            auto bad = good; bad.insert("data",QString::fromLatin1(corrupt.at(index).toBase64()));
            const auto channel=QString("bad%1").arg(index); QVERIFY(q.append(scope,channel,bad,&error));
            const auto page=q.records(scope).data;
            QVERIFY(!page.value("items").toArray().last().toObject().value("valid").toBool());
            QVERIFY(q.dispose("quarantineHead",scope,channel,page.value("contentWatermark").toString(),"malformed binary exported","guard",{scope,{}}).ok());
        }
        PublishRequest request; request.bindingId={"unresolved-binding"}; request.forwardRuleId=ForwardRuleId{"unresolved-rule"};
        request.value=std::numeric_limits<qint64>::max(); request.quality.validity=Validity::Bad;
        request.quality.blocked=true; request.quality.protocolRawCode=QByteArray::fromHex("f1ff");
        Timestamp timestamp; timestamp.absoluteUtc=QDateTime::currentDateTimeUtc(); timestamp.quality.clockFailure=true;
        request.sourceTimestamp=timestamp; request.propagation={{std::numeric_limits<quint64>::max()},64,{"input"},{"source"},std::numeric_limits<quint64>::max()};
        QVERIFY(q.append(scope,"good",ForwardReplay::encode(request),&error)); const auto page=q.records(scope).data;
        QVERIFY(page.value("items").toArray().last().toObject().value("valid").toBool());
        QCOMPARE(q.dispose("quarantineHead",scope,"good",page.value("contentWatermark").toString(),"references alone cannot authorize quarantine","healthy",{scope,{}}).code,QString("QUEUE_HEAD_VALID"));
    }
    void rawCorruptionIsExportedAndOversizeContentCannotBeDiscardedWithoutCompleteWatermark() {
        QTemporaryDir dir; DurableForwardQueue q; QString error; const auto path=dir.filePath("queue.db"); QVERIFY(q.open(path,&error));
        QVERIFY(q.append(other,"x",payload(1),&error)); QVERIFY(sql(path,"UPDATE requests SET payload='{broken',sha256='invalid'"));
        auto page=q.records(other).data; const auto row=page.value("items").toArray().first().toObject();
        QCOMPARE(QByteArray::fromBase64(row.value("payloadBase64").toString().toLatin1()),QByteArray("{broken")); QVERIFY(!row.value("valid").toBool());
        const auto token=page.value("contentWatermark").toString();
        QVERIFY(sql(path,"UPDATE requests SET payload=replace(hex(zeroblob(20000)),'0','x')"));
        page=q.records(other).data; QVERIFY(page.value("contentWatermark").isNull());
        QVERIFY(page.value("items").toArray().first().toObject().value("exportTruncated").toBool());
        QCOMPARE(QByteArray::fromBase64(page.value("items").toArray().first().toObject().value("payloadBase64").toString().toLatin1()).size(),32768);
        QCOMPARE(q.dispose("discardScope",other,{},token,"incomplete must remain","oversize",{scope,{}}).code,QString("QUEUE_EXPORT_INCOMPLETE"));
        QCOMPARE(q.status().value("count").toString(),QString("1"));
    }
    void versionOneMigrationPreservesRawRequestsAndLargeCursorsStayStrings() {
        QTemporaryDir dir; const auto path=dir.filePath("queue.db");
        QVERIFY(sql(path,"CREATE TABLE requests(id INTEGER PRIMARY KEY AUTOINCREMENT,scope TEXT NOT NULL,channel TEXT NOT NULL,payload TEXT NOT NULL,sha256 TEXT NOT NULL,bytes INTEGER NOT NULL,stored_at TEXT NOT NULL,attempts INTEGER NOT NULL DEFAULT 0,last_error TEXT NOT NULL DEFAULT '')"));
        QVERIFY(sql(path,"CREATE TABLE meta(key TEXT PRIMARY KEY,value TEXT NOT NULL)"));
        QVERIFY(sql(path,"INSERT INTO requests(scope,channel,payload,sha256,bytes,stored_at) VALUES('"+other+"','legacy','{legacy','unchanged',7,'2026-10-03T00:00:00.000Z')"));
        QVERIFY(sql(path,"UPDATE sqlite_sequence SET seq=9007199254740992 WHERE name='requests'")); QVERIFY(sql(path,"PRAGMA user_version=1"));
        DurableForwardQueue q; QString error; QVERIFY2(q.open(path,&error),qPrintable(error));
        QCOMPARE(QByteArray::fromBase64(q.records(other).data.value("items").toArray().first().toObject().value("payloadBase64").toString().toLatin1()),QByteArray("{legacy"));
        QVERIFY(q.append(other,"modern",payload(1),&error));
        const auto page=q.records(other,"0",1).data; QCOMPARE(page.value("nextAfter").toString(),QString("1"));
        const auto next=q.records(other,page.value("nextAfter").toString(),1).data;
        QCOMPARE(next.value("items").toArray().first().toObject().value("id").toString(),QString("9007199254740993"));
        QVERIFY(next.value("nextAfter").isNull());
    }
    void writerReadErrorsNeverReturnPartialScopeProtectionExportOrDispositionHistory() {
        QTemporaryDir dir; const auto path=dir.filePath("queue.db"); DurableForwardQueue q; QString error;
        QVERIFY(q.open(path,&error)); QVERIFY(q.append(other,"x",{{"broken",true}},&error)); QVERIFY(q.append(other,"x",{{"broken",true}},&error));
        for (int index=0; index<2; ++index) {
            const auto token=q.records(other).data.value("contentWatermark").toString();
            QVERIFY(q.dispose("quarantineHead",other,"x",token,"bad head exported","read-error-fixture",{scope,{}}).ok());
        }
        // SQLite integer overflow fails during stepping, without a test-only writer hook.
        QVERIFY(sql(path,"ALTER TABLE requests RENAME TO original_requests"));
        QVERIFY(sql(path,"CREATE VIEW requests AS SELECT id,CASE WHEN id=2 THEN abs(-9223372036854775808)||'' ELSE scope END AS scope,channel,payload,sha256,bytes,stored_at,attempts,last_error,isolated FROM original_requests"));
        QCOMPARE(q.scopeIds().status,503); QCOMPARE(q.scopes(scope).status,503); QCOMPARE(q.records(other).status,503);
        QVERIFY(q.heads(other).isEmpty()); QVERIFY(!q.status().value("ready").toBool());
        QCOMPARE(q.dispose("discardScope",other,{},QString(64,'a'),"must not delete partial read","read-error",{scope,{}}).status,503);
        QVERIFY(sql(path,"DROP VIEW requests")); QVERIFY(sql(path,"ALTER TABLE original_requests RENAME TO requests"));
        QCOMPARE(q.status().value("count").toString(),QString("2")); QVERIFY(q.scopeIds().ok());
        QVERIFY(sql(path,"ALTER TABLE dispositions RENAME TO original_dispositions"));
        QVERIFY(sql(path,"CREATE VIEW dispositions AS SELECT id,time,action,scope,channel,watermark,CASE WHEN id=1 THEN abs(-9223372036854775808)||'' ELSE reason END AS reason,trace,actor,records,bytes,first_id,last_id FROM original_dispositions"));
        QCOMPARE(q.dispositions(0,2).status,503);
        QVERIFY(sql(path,"DROP VIEW dispositions")); QVERIFY(sql(path,"ALTER TABLE original_dispositions RENAME TO dispositions"));
        QCOMPARE(q.dispositions().data.value("total").toInt(),2);
    }
    void failedVersionOneUpgradeRollsBackAddedColumnAndKeepsRawRecordsThenCanRetry() {
        QTemporaryDir dir; const auto path=dir.filePath("queue.db"); QString error;
        QVERIFY(sql(path,"CREATE TABLE requests(id INTEGER PRIMARY KEY AUTOINCREMENT,scope TEXT NOT NULL,channel TEXT NOT NULL,payload TEXT NOT NULL,sha256 TEXT NOT NULL,bytes INTEGER NOT NULL,stored_at TEXT NOT NULL,attempts INTEGER NOT NULL DEFAULT 0,last_error TEXT NOT NULL DEFAULT '')"));
        QVERIFY(sql(path,"CREATE TABLE meta(key TEXT PRIMARY KEY,value TEXT NOT NULL)"));
        QVERIFY(sql(path,"INSERT INTO requests(scope,channel,payload,sha256,bytes,stored_at) VALUES('"+other+"','legacy','{original','unchanged',9,'2026-10-03T00:00:00.000Z')"));
        QVERIFY(sql(path,"CREATE TABLE dispositions(legacy TEXT NOT NULL)")); QVERIFY(sql(path,"INSERT INTO dispositions VALUES('retained-existing-data')"));
        QVERIFY(sql(path,"PRAGMA user_version=1"));
        { DurableForwardQueue q; QVERIFY(!q.open(path,&error)); QVERIFY(!error.isEmpty()); }
        QCOMPARE(scalar(path,"PRAGMA user_version").toInt(),1);
        QCOMPARE(scalar(path,"SELECT COUNT(*) FROM pragma_table_info('requests') WHERE name='isolated'").toInt(),0);
        QCOMPARE(scalar(path,"SELECT payload FROM requests").toString(),QString("{original"));
        QCOMPARE(scalar(path,"SELECT legacy FROM dispositions").toString(),QString("retained-existing-data"));
        QVERIFY(sql(path,"ALTER TABLE dispositions RENAME TO retained_legacy_dispositions"));
        DurableForwardQueue q; QVERIFY2(q.open(path,&error),qPrintable(error));
        QCOMPARE(scalar(path,"PRAGMA user_version").toInt(),2);
        QCOMPARE(QByteArray::fromBase64(q.records(other).data.value("items").toArray().first().toObject().value("payloadBase64").toString().toLatin1()),QByteArray("{original"));
        QCOMPARE(scalar(path,"SELECT legacy FROM retained_legacy_dispositions").toString(),QString("retained-existing-data"));
    }
};
QTEST_GUILESS_MAIN(Tests)
#include "durable_forward_queue_tests.moc"
