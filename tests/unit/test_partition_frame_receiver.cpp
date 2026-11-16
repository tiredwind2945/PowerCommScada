#include "powercommscada/integration/forward/PartitionFrameReceiver.h"
#include "powercommscada/integration/forward/PartitionFrameWorkerGroup.h"
#include "powercommscada/integration/forward/SharedPartitionFrameWorkerGroup.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>
#include <QElapsedTimer>
#include <QThread>
#include <atomic>
#include <utility>
using namespace powercommscada;
using namespace integration::forward_;
using namespace realtime;
using namespace PowerComm::ForwardWire;
namespace {
// Most fixtures use schema 1 wire payloads. Keep their plan explicit now
// that production defaults to extended, compact schema 2 snapshots.
auto buildLegacyPartitionPlan(QString project, QString revision, QString node, quint64 version,
                              QVector<RuntimePartitionInput> inputs)
{
    return buildRuntimePartitionPlan(std::move(project), std::move(revision), std::move(node),
        version, std::move(inputs), nullptr, nullptr, RuntimePartitionLimits::PointsPerPartition);
}
QByteArray encode(const QJsonObject &o) { return QJsonDocument(o).toJson(QJsonDocument::Compact); }
QJsonObject common(QString type,int n) {
    return {{"protocolVersion","1"},{"schemaVersion",1},{"messageType",type},
        {"projectId","project"},{"nodeId","node"},{"instanceId","instance"},
        {"configRevision","revision"},{"streamId",QString("stream-%1").arg(n)}};
}
QJsonObject point(int n) {
    return {{"pointId",QString("point-%1").arg(n)},{"bindingId",QString("binding-%1").arg(n)},
        {"channelId",QString("channel-%1").arg(n)},{"sourceGeneration","1"},
        {"value",QJsonObject{{"kind","singlePoint"},{"value",true}}},
        {"quality",QJsonObject{{"validity","good"},{"freshness","fresh"},{"test",false},{"substituted",false},{"raw",QJsonValue::Null}}},
        {"sourceTime",QJsonValue::Null},{"receivedTime",QJsonObject{{"seconds","123"},{"nanos",5}}}};
}
QByteArray begin(int n) { auto o=common("BeginPointSnapshot",n);o["snapshotId"]=QString("snapshot-%1").arg(n);o["pointCount"]=1;o["chunkCount"]=1;o["nextSequence"]="42";return encode(o); }
QByteArray chunk(int n) { auto o=common("PointSnapshotChunk",n);o["snapshotId"]=QString("snapshot-%1").arg(n);o["chunkIndex"]=0;o["points"]=QJsonArray{point(n)};return encode(o); }
QByteArray cursor(int n) { auto o=common("PointSnapshotCursor",n);o["snapshotId"]=QString("snapshot-%1").arg(n);o["nextSequence"]="42";o["sourceGenerations"]=QJsonArray{QJsonObject{{"bindingId",QString("binding-%1").arg(n)},{"generation","1"}}};return encode(o); }
QByteArray end(int n) {
    auto o=common("EndPointSnapshot",n);o["snapshotId"]=QString("snapshot-%1").arg(n);o["pointCount"]=1;o["chunkCount"]=1;o["nextSequence"]="42";
    const auto data=chunk(n);const quint64 size=data.size();char prefix[8];
    for(int i=0;i<8;++i)prefix[i]=char((size>>(56-8*i))&255);
    QCryptographicHash digest(QCryptographicHash::Sha256);digest.addData(QByteArrayView(prefix,8));digest.addData(data);
    o["chunksSha256"]=QString::fromLatin1(digest.result().toHex());return encode(o);
}
QByteArray delta(int n,quint64 sequence) {auto o=common("PointUpdateBatch",n);auto p=point(n);p["sequence"]=QString::number(sequence);o["updates"]=QJsonArray{p};return encode(o);}
bool open(ForwardSessionGuard &guard,QString actualRevision="revision") {
    ForwardHello h;h.nodeId="node";h.instanceId="instance";h.machineIdentityId="machine";h.mode=ForwardMode::Managed;h.appliedConfigRevision=std::move(actualRevision);
    h.capabilities={"pointUpdateBatch","pointSnapshotCursor","capabilityNegotiationV1","partitionedPointStreamV1"};
    h.maxBatchBytes=1024*1024;h.supportedValueKinds={"singlePoint"};h.sourceProtocols={"iec104"};
    RegisteredForwardNode n{"node","machine",true,true,{"project"}};
    return guard.open(h,u"machine",n,{"pointUpdateBatch"},{"singlePoint"},{"iec104"},{{"project","revision"}},7,{"partitionedPointStreamV1"});
}
}
class PartitionFrameReceiverTest : public QObject {
    Q_OBJECT
private slots:
    void extendedBudgetScalesWithConfiguredNodes()
    {
        const auto one=SharedPartitionFrameBudget::extendedSnapshots(1);
        QVERIFY(one.valid());QCOMPARE(one.maximumNodes,qsizetype(1));
        QCOMPARE(one.globalTotalBytes,qsizetype(1040)*1024*1024);
        const auto full=SharedPartitionFrameBudget::extendedSnapshots(16);
        QVERIFY(full.valid());QCOMPARE(full.globalTotalBytes,qsizetype(5120)*1024*1024);
        QVERIFY(!SharedPartitionFrameBudget::extendedSnapshots(0).valid());
        QVERIFY(!SharedPartitionFrameBudget::extendedSnapshots(17).valid());
    }
    void extendedPlanRejectsLegacySnapshot()
    {
        auto plan=buildRuntimePartitionPlan("project","revision","node",1,{{"point-0","binding-0","channel-0"}},nullptr,nullptr,100000);QVERIFY(plan);
        auto store=std::make_shared<PartitionedPointStore>(*plan);QVERIFY(store->openSession("instance",7));
        GlobalPartitionWriterPool pool;PartitionWriterRoute route{"project","revision","node",1};QVERIFY(pool.installRoute(route,store));
        QHash<QString,TrustedSnapshotBinding> bindings{{"point-0",{"binding-0","channel-0","iec104","singlePoint",1}}};
        PartitionFrameReceiver receiver(*plan,bindings,route,store,pool);QVERIFY(receiver.valid());
        ForwardHello h;h.nodeId="node";h.instanceId="instance";h.machineIdentityId="machine";h.mode=ForwardMode::Managed;
        h.appliedConfigRevision="revision";h.capabilities={"pointUpdateBatch","pointSnapshotCursor","capabilityNegotiationV1","partitionedPointStreamV1","pointSnapshotCompactV2"};
        h.maxBatchBytes=1024*1024;h.supportedValueKinds={"singlePoint"};h.sourceProtocols={"iec104"};
        RegisteredForwardNode node{"node","machine",true,true,{"project"}};ForwardSessionGuard guard;
        QVERIFY(guard.open(h,u"machine",node,{"pointUpdateBatch"},{"singlePoint"},{"iec104"},{{"project","revision"}},7,{"partitionedPointStreamV1","pointSnapshotCompactV2"}));
        const auto c=*store->cursor(plan->partitions.first().partitionId);PartitionDataFrame frame;
        frame.identity={"project","revision","node","instance",c.partitionId,c.planSha256,7,c.incarnation};
        frame.kind=PartitionDataKind::SnapshotBegin;frame.sequence=42;frame.payload=begin(0);
        QCOMPARE(receiver.receive(frame,PartitionFrameSessionSnapshot(guard),1).outcome,PartitionFrameResult::Outcome::ResyncRequired);
        QCOMPARE(store->status().current,0);
    }
    void sharedDecoderRecoversAlongsideContinuouslyRefilledLiveQueues() {
        QVector<RuntimePartitionInput> points;QHash<QString,TrustedSnapshotBinding> bindings;
        for(int i=0;i<80;++i){
            const auto p=QString("point-%1").arg(i),b=QString("binding-%1").arg(i),c=QString("channel-%1").arg(i);
            points.append({p,b,c});bindings.insert(p,{b,c,"iec104","singlePoint",1});
        }
        const auto plan=buildLegacyPartitionPlan("project","revision","node",1,points);QVERIFY(plan);
        auto store=std::make_shared<PartitionedPointStore>(*plan);QVERIFY(store->openSession("instance",7));
        SharedPartitionFrameWorkerGroup group;
        QVERIFY(group.registerRoute(*plan,bindings,{"project","revision","node",1},store,
            [](QStringView,const PointPartitionBatch &){QThread::msleep(1);return true;}));
        ForwardSessionGuard guard;QVERIFY(open(guard));const PartitionFrameSessionSnapshot session(guard);
        QHash<QString,int> numbers;QVector<QString> ids(80);
        for(const auto &part:plan->partitions){const int n=part.channelId.mid(8).toInt();numbers.insert(part.partitionId,n);ids[n]=part.partitionId;}
        auto send=[&](int n,PartitionDataKind kind,QByteArray payload,quint64 sequence=42){
            const auto c=store->cursor(ids[n]);if(!c)return false;
            PartitionDataFrame f;f.identity={"project","revision","node","instance",c->partitionId,c->planSha256,7,c->incarnation};
            f.kind=kind;f.payload=std::move(payload);f.sequence=sequence;
            if(kind==PartitionDataKind::SyncBarrier){f.streamId=QString("stream-%1").arg(n);f.snapshotId=QString("snapshot-%1").arg(n);}
            return group.submit(session,encodePartitionDataFrame(f)).status==PartitionFrameSubmitStatus::Accepted;
        };
        for(int n=0;n<80;++n){QVERIFY(send(n,PartitionDataKind::SnapshotBegin,begin(n)));QVERIFY(send(n,PartitionDataKind::SnapshotChunk,chunk(n)));QVERIFY(send(n,PartitionDataKind::SnapshotCursor,cursor(n)));QVERIFY(send(n,PartitionDataKind::SnapshotEnd,end(n)));}
        auto drain=[&]{QElapsedTimer t;t.start();while(group.status().items && t.elapsed()<5000){for(const auto &r:group.takeResults())if(r.value.nodeProtocolError || r.value.result.outcome==PartitionFrameResult::Outcome::ResyncRequired)return false;QTest::qWait(1);}return group.status().items==0;};
        QVERIFY(drain());for(int n=0;n<80;++n)QVERIFY(send(n,PartitionDataKind::SyncBarrier,{}));QVERIFY(drain());QCOMPARE(store->status().current,80);
        const int target=numbers.value(plan->partitions.last().partitionId);
        for(int n=0;n<80;++n)if(n!=target)QVERIFY(send(n,PartitionDataKind::Delta,delta(n,42)));
        QVERIFY(send(target,PartitionDataKind::Resync,{},1));
        bool restarted=false,snapshotAck=false;int liveAfterResync=0;QElapsedTimer deadline;deadline.start();
        while(!snapshotAck && deadline.elapsed()<5000){
            const auto results=group.takeResults();
            for(const auto &r:results){
                QVERIFY(!r.value.nodeProtocolError);if(!r.value.result.ack)continue;
                const auto &ack=*r.value.result.ack;const int n=numbers.value(ack.identity.partitionId);
                if(n==target && ack.kind==PartitionDataKind::ResyncAck){
                    QVERIFY(!restarted);restarted=true;
                    const auto fresh=[](QByteArray payload){auto o=QJsonDocument::fromJson(payload).object();o["streamId"]=o["streamId"].toString()+"-fresh";o["snapshotId"]=o["snapshotId"].toString()+"-fresh";return encode(o);};
                    const auto newChunk=fresh(chunk(n));auto newEnd=QJsonDocument::fromJson(fresh(end(n))).object();
                    const quint64 size=newChunk.size();char prefix[8];for(int i=0;i<8;++i)prefix[i]=char((size>>(56-8*i))&255);
                    QCryptographicHash digest(QCryptographicHash::Sha256);digest.addData(QByteArrayView(prefix,8));digest.addData(newChunk);
                    newEnd["chunksSha256"]=QString::fromLatin1(digest.result().toHex());
                    QVERIFY(send(n,PartitionDataKind::SnapshotBegin,fresh(begin(n))));QVERIFY(send(n,PartitionDataKind::SnapshotChunk,newChunk));QVERIFY(send(n,PartitionDataKind::SnapshotCursor,fresh(cursor(n))));QVERIFY(send(n,PartitionDataKind::SnapshotEnd,encode(newEnd)));
                }else if(n==target && ack.kind==PartitionDataKind::SnapshotAck)snapshotAck=true;
                else if(ack.kind==PartitionDataKind::DeltaAck){
                    if(restarted&&!snapshotAck)++liveAfterResync;
                    QVERIFY(send(n,PartitionDataKind::Delta,delta(n,ack.sequence+1),ack.sequence+1));
                }
            }
            QTest::qWait(1);
        }
        QVERIFY(restarted);QVERIFY(snapshotAck);QVERIFY(liveAfterResync>0);
        QVERIFY2(liveAfterResync<=16,qPrintable(QString("snapshot waited behind %1 live commits").arg(liveAfterResync)));
        QCOMPARE(store->status().current,79); // Snapshot alone is not a readiness proof.
        group.stop();
    }
    void snapshotBoundaryWaitsForDurableConsumerBeforeAck() {
        SharedPartitionFrameWorkerGroup group;
        auto plan=buildLegacyPartitionPlan("project","revision","node",1,{{"point-0","binding-0","channel-0"}});QVERIFY(plan);
        auto store=std::make_shared<PartitionedPointStore>(*plan);QVERIFY(store->openSession("instance",7));
        QHash<QString,TrustedSnapshotBinding> bindings{{"point-0",{"binding-0","channel-0","iec104","singlePoint",1}}};
        std::atomic<int> attempts{0};std::atomic<bool> available{false},valid{true};
        QVERIFY(group.registerRoute(*plan,bindings,{"project","revision","node",1},store,{},
            [&](QStringView partition,const PointPartitionSnapshot &snapshot){++attempts;
                if(partition!=plan->partitions[0].partitionId || snapshot.points.size()!=1 || snapshot.nextSequence!=42)valid=false;
                return available.load();}));
        ForwardSessionGuard guard;QVERIFY(open(guard));const PartitionFrameSessionSnapshot session(guard);
        const auto c=*store->cursor(plan->partitions[0].partitionId);
        PartitionDataFrame f;f.identity={"project","revision","node","instance",c.partitionId,c.planSha256,7,c.incarnation};f.sequence=42;
        auto send=[&](PartitionDataKind kind,QByteArray payload){f.kind=kind;f.payload=std::move(payload);
            QCOMPARE(group.submit(session,encodePartitionDataFrame(f)).status,PartitionFrameSubmitStatus::Accepted);
            QTRY_VERIFY_WITH_TIMEOUT(group.status().completed>0,3000);group.takeResults();};
        send(PartitionDataKind::SnapshotBegin,begin(0));send(PartitionDataKind::SnapshotChunk,chunk(0));send(PartitionDataKind::SnapshotCursor,cursor(0));
        f.kind=PartitionDataKind::SnapshotEnd;f.payload=end(0);
        QCOMPARE(group.submit(session,encodePartitionDataFrame(f)).status,PartitionFrameSubmitStatus::Accepted);
        QTRY_VERIFY_WITH_TIMEOUT(attempts.load()>=2,3000);QCOMPARE(group.status().completed,0);QCOMPARE(group.status().items,1);
        available=true;QTRY_VERIFY_WITH_TIMEOUT(group.status().completed==1,3000);
        auto result=group.takeResults();QVERIFY(valid.load());QVERIFY(result.first().value.result.ack);
        QCOMPARE(result.first().value.result.ack->kind,PartitionDataKind::SnapshotAck);QCOMPARE(group.status().items,0);
        const auto committedAttempts=attempts.load();send(PartitionDataKind::SnapshotEnd,end(0));QCOMPARE(attempts.load(),committedAttempts);
    }
    void historyHoldsOriginalBatchCreditUntilCommitAndFencesRetry_data() {
        QTest::addColumn<bool>("expires");
        QTest::newRow("retry-duplicate-and-revoke") << false;
        QTest::newRow("database-failure-deadline") << true;
    }
    void historyHoldsOriginalBatchCreditUntilCommitAndFencesRetry() {
        QFETCH(bool,expires);
        SharedPartitionFrameWorkerGroup group;
        auto plan=buildLegacyPartitionPlan("project","revision","node",1,{{"point-0","binding-0","channel-0"}});QVERIFY(plan);
        auto store=std::make_shared<PartitionedPointStore>(*plan);QVERIFY(store->openSession("instance",7));
        QHash<QString,TrustedSnapshotBinding> bindings{{"point-0",{"binding-0","channel-0","iec104","singlePoint",1}}};
        std::atomic<int> attempts{0},commits{0};std::atomic<bool> available{false},valid{true};
        QVERIFY(group.registerRoute(*plan,bindings,{"project","revision","node",1},store,
            [&](QStringView partition,const PointPartitionBatch &batch) {
                ++attempts;
                if(partition!=plan->partitions[0].partitionId || batch.updates.size()!=1
                    || batch.updates[0].sequence!=42 || batch.updates[0].point.sourceTime
                    || batch.updates[0].point.receivedTime.nanos!=5)valid=false;
                if(!available)return false;
                ++commits;return true;
            }));
        ForwardSessionGuard guard;QVERIFY(open(guard));const PartitionFrameSessionSnapshot session(guard);
        auto c=*store->cursor(plan->partitions[0].partitionId);
        PartitionDataFrame f;f.identity={"project","revision","node","instance",c.partitionId,c.planSha256,7,c.incarnation};f.sequence=42;
        auto send=[&](PartitionDataKind kind,QByteArray payload){f.kind=kind;f.payload=std::move(payload);
            QCOMPARE(group.submit(session,encodePartitionDataFrame(f)).status,PartitionFrameSubmitStatus::Accepted);
            QTRY_VERIFY_WITH_TIMEOUT(group.status().completed>0,3000);group.takeResults();};
        send(PartitionDataKind::SnapshotBegin,begin(0));send(PartitionDataKind::SnapshotChunk,chunk(0));
        send(PartitionDataKind::SnapshotCursor,cursor(0));send(PartitionDataKind::SnapshotEnd,end(0));
        QCOMPARE(attempts.load(),0); // Restored/current snapshots never manufacture history.
        f.kind=PartitionDataKind::Delta;f.payload=delta(0,42);
        QCOMPARE(group.submit(session,encodePartitionDataFrame(f)).status,PartitionFrameSubmitStatus::Accepted);
        QTRY_VERIFY_WITH_TIMEOUT(attempts.load()>=2,3000);
        QCOMPARE(group.status().items,1);QCOMPARE(group.status().completed,0);QVERIFY(group.takeResults().isEmpty());
        if(expires) {
            QTRY_VERIFY_WITH_TIMEOUT(group.status().completed==1,32000);
            const auto failed=group.takeResults();QVERIFY(failed[0].value.nodeProtocolError);
            QCOMPARE(failed[0].value.result.outcome,PartitionFrameResult::Outcome::ConsumerFailed);
            QVERIFY(!failed[0].value.result.ack);QVERIFY(!store->cursor(c.partitionId));
            QCOMPARE(commits.load(),0);QCOMPARE(group.status().items,0);group.stop();return;
        }
        available=true;QTRY_VERIFY_WITH_TIMEOUT(group.status().completed==1,3000);
        const auto committed=group.takeResults();QVERIFY(committed[0].value.result.ack);QVERIFY(valid.load());QCOMPARE(commits.load(),1);
        QCOMPARE(group.status().items,0);
        // An ACK lost on the wire is a duplicate, not another history write.
        send(PartitionDataKind::Delta,delta(0,42));QCOMPARE(commits.load(),1);
        available=false;f.sequence=43;f.payload=delta(0,43);
        QCOMPARE(group.submit(session,encodePartitionDataFrame(f)).status,PartitionFrameSubmitStatus::Accepted);
        const auto before=attempts.load();QTRY_VERIFY_WITH_TIMEOUT(attempts.load()>before,3000);
        group.fenceNode(u"node");QTRY_VERIFY_WITH_TIMEOUT(group.status().completed==1,3000);
        const auto fenced=group.takeResults();QVERIFY(!fenced[0].value.result.ack);QCOMPARE(commits.load(),1);
        group.stop();
    }
    void completeSnapshotDeltaBarrierAndIsolateGap() {
        QVector<RuntimePartitionInput> points;
        for(int i=0;i<2;++i)points.append({QString("point-%1").arg(i),QString("binding-%1").arg(i),QString("channel-%1").arg(i)});
        auto plan=buildLegacyPartitionPlan("project","revision","node",1,points);QVERIFY(plan);
        auto store=std::make_shared<PartitionedPointStore>(*plan);QVERIFY(store->openSession("instance",7));
        GlobalPartitionWriterPool pool;PartitionWriterRoute route{"project","revision","node",1};QVERIFY(pool.installRoute(route,store));
        QHash<QString,TrustedSnapshotBinding> bindings;
        for(int i=0;i<2;++i)bindings.insert(QString("point-%1").arg(i),{QString("binding-%1").arg(i),QString("channel-%1").arg(i),"iec104","singlePoint",1});
        PartitionFrameReceiver receiver(*plan,bindings,route,store,pool);QVERIFY(receiver.valid());
        ForwardSessionGuard guard;QVERIFY(open(guard));
        const PartitionFrameSessionSnapshot session(guard);
        auto frame=[&](int n,PartitionDataKind kind,QByteArray payload,quint64 sequence=42) {
            QString partition;
            for (const auto &p : plan->partitions) if (p.channelId == QString("channel-%1").arg(n)) partition=p.partitionId;
            const auto c=*store->cursor(partition);
            PartitionDataFrame f;f.identity={"project","revision","node","instance",partition,c.planSha256,7,c.incarnation};f.kind=kind;f.sequence=sequence;f.payload=std::move(payload);return f;
        };
        auto completion=[&]() -> PartitionFrameResult {
            for(int i=0;i<300;++i){auto rows=pool.takeResults();if(!rows.isEmpty())return receiver.completed(rows.first(),session);QTest::qWait(10);}
            return {};
        };
        for(int n=0;n<2;++n) {
            QCOMPARE(receiver.receive(frame(n,PartitionDataKind::SnapshotBegin,begin(n)),session,1).outcome,PartitionFrameResult::Outcome::Accepted);
            QCOMPARE(receiver.receive(frame(n,PartitionDataKind::SnapshotChunk,chunk(n)),session,2).outcome,PartitionFrameResult::Outcome::Accepted);
            QCOMPARE(receiver.receive(frame(n,PartitionDataKind::SnapshotCursor,cursor(n)),session,3).outcome,PartitionFrameResult::Outcome::Accepted);
            QCOMPARE(store->status().current,n);
            if (n==0) {
                auto broken=QJsonDocument::fromJson(end(n)).object();broken["chunksSha256"]=QString(64,'0');
                QCOMPARE(receiver.receive(frame(n,PartitionDataKind::SnapshotEnd,encode(broken)),session,4).outcome,PartitionFrameResult::Outcome::ResyncRequired);
                QCOMPARE(store->status().current,0);
                QCOMPARE(receiver.receive(frame(n,PartitionDataKind::SnapshotBegin,begin(n)),session,5).outcome,PartitionFrameResult::Outcome::Accepted);
                QCOMPARE(receiver.receive(frame(n,PartitionDataKind::SnapshotChunk,chunk(n)),session,6).outcome,PartitionFrameResult::Outcome::Accepted);
                QCOMPARE(receiver.receive(frame(n,PartitionDataKind::SnapshotCursor,cursor(n)),session,7).outcome,PartitionFrameResult::Outcome::Accepted);
            }
            auto received=receiver.receive(frame(n,PartitionDataKind::SnapshotEnd,end(n)),session,4);
            QCOMPARE(received.outcome,PartitionFrameResult::Outcome::Pending);QVERIFY(!received.ack);
            auto done=completion();QVERIFY(done.ack);QCOMPARE(done.ack->kind,PartitionDataKind::SnapshotAck);
            auto barrier=frame(n,PartitionDataKind::SyncBarrier,{});barrier.streamId=QString("stream-%1").arg(n);barrier.snapshotId=QString("snapshot-%1").arg(n);
            QCOMPARE(receiver.receive(barrier,session,5).outcome,PartitionFrameResult::Outcome::Pending);
            auto applied=completion();QVERIFY(applied.ack);QCOMPARE(applied.ack->kind,PartitionDataKind::SyncBarrierAck);
        }
        QCOMPARE(store->status().current,2);
        auto update=frame(1,PartitionDataKind::Delta,delta(1,42));
        QCOMPARE(receiver.receive(update,session,6).outcome,PartitionFrameResult::Outcome::Pending);
        QCOMPARE(receiver.receive(update,session,6).outcome,PartitionFrameResult::Outcome::Pending);
        auto applied=completion();QVERIFY(applied.ack);QCOMPARE(applied.ack->kind,PartitionDataKind::DeltaAck);
        auto repeated=receiver.receive(update,session,7);QCOMPARE(repeated.outcome,PartitionFrameResult::Outcome::Duplicate);QVERIFY(repeated.ack);
        auto gap=frame(0,PartitionDataKind::Delta,delta(0,45),45);
        const auto resync=receiver.receive(gap,session,8);
        QCOMPARE(resync.outcome,PartitionFrameResult::Outcome::ResyncRequired);
        QVERIFY(resync.ack);QCOMPARE(resync.ack->kind,PartitionDataKind::ResyncAck);
        QCOMPARE(resync.ack->identity.incarnation,gap.identity.incarnation+1);
        PartitionDataFrame oldRequest;oldRequest.identity=gap.identity;oldRequest.kind=PartitionDataKind::Resync;oldRequest.sequence=1;
        const auto repeatedResync=receiver.receive(oldRequest,session,8);
        QCOMPARE(repeatedResync.outcome,PartitionFrameResult::Outcome::Duplicate);QVERIFY(repeatedResync.ack);
        QCOMPARE(repeatedResync.ack->identity.incarnation,resync.ack->identity.incarnation);
        ForwardSessionGuard noSession;const PartitionFrameSessionSnapshot revoked(noSession);
        QCOMPARE(receiver.receive(oldRequest,revoked,8).outcome,PartitionFrameResult::Outcome::Rejected);
        QCOMPARE(store->status().current,1);QCOMPARE(store->status().stale,1);
        update=frame(1,PartitionDataKind::Delta,delta(1,43),43);
        QCOMPARE(receiver.receive(update,session,9).outcome,PartitionFrameResult::Outcome::Pending);
        auto next=frame(1,PartitionDataKind::Delta,delta(1,44),44);
        QCOMPARE(receiver.receive(next,session,10).outcome,PartitionFrameResult::Outcome::ResyncRequired);
        QVERIFY(!completion().ack);QCOMPARE(store->status().current,0);
    }
    void revokedSessionCannotAcknowledgeQueuedSnapshot() {
        QVector<RuntimePartitionInput> points{{"point-0","binding-0","channel-0"}};
        auto plan=buildLegacyPartitionPlan("project","revision","node",1,points);QVERIFY(plan);
        auto store=std::make_shared<PartitionedPointStore>(*plan);QVERIFY(store->openSession("instance",7));
        GlobalPartitionWriterPool pool;PartitionWriterRoute route{"project","revision","node",1};QVERIFY(pool.installRoute(route,store));
        QHash<QString,TrustedSnapshotBinding> bindings{{"point-0",{"binding-0","channel-0","iec104","singlePoint",1}}};
        PartitionFrameReceiver receiver(*plan,bindings,route,store,pool);QVERIFY(receiver.valid());
        ForwardSessionGuard guard;QVERIFY(open(guard));const PartitionFrameSessionSnapshot session(guard);
        const auto capturedCursor=*store->cursor(plan->partitions[0].partitionId);
        auto frame=[&](PartitionDataKind kind,QByteArray payload) { PartitionDataFrame f;
            f.identity={"project","revision","node","instance",capturedCursor.partitionId,capturedCursor.planSha256,7,capturedCursor.incarnation};
            f.kind=kind;f.sequence=42;f.payload=std::move(payload);return f; };
        QCOMPARE(receiver.receive(frame(PartitionDataKind::SnapshotBegin,begin(0)),session,1).outcome,PartitionFrameResult::Outcome::Accepted);
        QCOMPARE(receiver.receive(frame(PartitionDataKind::SnapshotChunk,chunk(0)),session,2).outcome,PartitionFrameResult::Outcome::Accepted);
        QCOMPARE(receiver.receive(frame(PartitionDataKind::SnapshotCursor,cursor(0)),session,3).outcome,PartitionFrameResult::Outcome::Accepted);
        QCOMPARE(receiver.receive(frame(PartitionDataKind::SnapshotEnd,end(0)),session,4).outcome,PartitionFrameResult::Outcome::Pending);
        guard.clear();store->closeSession();const PartitionFrameSessionSnapshot revoked(guard);
        QVector<GlobalPartitionWriteResult> results;
        for (int i=0; i<300 && results.isEmpty(); ++i) {results=pool.takeResults();if(results.isEmpty())QTest::qWait(10);}
        QVERIFY(!results.isEmpty());
        QVERIFY(!receiver.completed(results.first(),revoked).ack);
        QCOMPARE(store->status().current,0);
    }
    void senderResyncIsIdempotentAndSessionBound() {
        auto plan=buildLegacyPartitionPlan("project","revision","node",1,{{"point-0","binding-0","channel-0"}});QVERIFY(plan);
        auto store=std::make_shared<PartitionedPointStore>(*plan);QVERIFY(store->openSession("instance",7));
        GlobalPartitionWriterPool pool;PartitionWriterRoute route{"project","revision","node",1};QVERIFY(pool.installRoute(route,store));
        QHash<QString,TrustedSnapshotBinding> bindings{{"point-0",{"binding-0","channel-0","iec104","singlePoint",1}}};
        PartitionFrameReceiver receiver(*plan,bindings,route,store,pool);QVERIFY(receiver.valid());
        ForwardSessionGuard guard;QVERIFY(open(guard));const PartitionFrameSessionSnapshot session(guard);
        const auto old=*store->cursor(plan->partitions[0].partitionId);
        PartitionDataFrame request;request.identity={"project","revision","node","instance",old.partitionId,old.planSha256,7,old.incarnation};
        request.kind=PartitionDataKind::Resync;request.sequence=1;
        const auto first=receiver.receive(request,session,1);QCOMPARE(first.outcome,PartitionFrameResult::Outcome::ResyncRequired);
        QVERIFY(first.ack);QCOMPARE(first.ack->kind,PartitionDataKind::ResyncAck);
        QCOMPARE(first.ack->identity.incarnation,old.incarnation+1);
        const auto duplicate=receiver.receive(request,session,2);QCOMPARE(duplicate.outcome,PartitionFrameResult::Outcome::Duplicate);
        QVERIFY(duplicate.ack);QCOMPARE(duplicate.ack->identity.incarnation,old.incarnation+1);
        auto wrong=request;wrong.identity.sessionEpoch=6;
        QCOMPARE(receiver.receive(wrong,session,3).outcome,PartitionFrameResult::Outcome::Rejected);
        ForwardSessionGuard staleGuard;QVERIFY(open(staleGuard,"old-revision"));
        const PartitionFrameSessionSnapshot staleSession(staleGuard);
        QCOMPARE(receiver.receive(request,staleSession,4).outcome,PartitionFrameResult::Outcome::Rejected);
        QCOMPARE(store->cursor(old.partitionId)->incarnation,old.incarnation+1);
    }
    void rawQueueRetainsCreditsAndResynchronizesOnlyTheFullPartition() {
        auto plan=buildLegacyPartitionPlan("project","revision","node",1,{{"point-0","binding-0","channel-0"},{"point-1","binding-1","channel-1"}});QVERIFY(plan);
        auto store=std::make_shared<PartitionedPointStore>(*plan);QVERIFY(store->openSession("instance",7));
        PartitionWriterRoute route{"project","revision","node",1};
        QHash<QString,TrustedSnapshotBinding> bindings{{"point-0",{"binding-0","channel-0","iec104","singlePoint",1}},
            {"point-1",{"binding-1","channel-1","iec104","singlePoint",1}}};
        PartitionFrameWorkerBudget budget;budget.partitionItems=1;budget.nodeItems=2;
        PartitionFrameWorkerGroup group(*plan,bindings,route,store,budget);QVERIFY(group.valid());
        ForwardSessionGuard guard;QVERIFY(open(guard));const PartitionFrameSessionSnapshot session(guard);
        QString partition0,partition1;
        for(const auto &part:plan->partitions) (part.channelId=="channel-0"?partition0:partition1)=part.partitionId;
        const auto c=*store->cursor(partition0);
        PartitionDataFrame frame;frame.identity={"project","revision","node","instance",c.partitionId,c.planSha256,7,c.incarnation};
        frame.sequence=42;frame.kind=PartitionDataKind::SnapshotBegin;frame.payload=begin(0);
        const auto accepted=group.submit(session,encodePartitionDataFrame(frame));QCOMPARE(accepted.status,PartitionFrameSubmitStatus::Accepted);
        QTRY_VERIFY_WITH_TIMEOUT(group.status().completed>=1,3000);
        QCOMPARE(group.status().items,1);QVERIFY(group.status().bytes>0);
        frame.kind=PartitionDataKind::SnapshotChunk;frame.payload=chunk(0);
        const auto overflow=group.submit(session,encodePartitionDataFrame(frame));
        QCOMPARE(overflow.status,PartitionFrameSubmitStatus::PartitionResyncScheduled);
        const auto c1=*store->cursor(partition1);
        frame.identity.partitionId=partition1;frame.identity.incarnation=c1.incarnation;
        frame.kind=PartitionDataKind::SnapshotBegin;frame.payload=begin(1);
        QCOMPARE(group.submit(session,encodePartitionDataFrame(frame)).status,PartitionFrameSubmitStatus::Accepted);
        QTRY_VERIFY_WITH_TIMEOUT(group.status().completed>=3,3000);
        const auto results=group.takeResults();QCOMPARE(results.size(),3);
        bool sawResync=false;
        for(const auto &result:results) if(result.result.ack) {
            QCOMPARE(result.result.ack->kind,PartitionDataKind::ResyncAck);
            QCOMPARE(result.result.ack->identity.incarnation,c.incarnation+1);sawResync=true;
        }
        QVERIFY(sawResync);QCOMPARE(group.status().items,0);QCOMPARE(group.status().bytes,0);
        QCOMPARE(store->cursor(partition1)->incarnation,c1.incarnation);
        ForwardSessionGuard stale;QVERIFY(open(stale,"old-revision"));
        QCOMPARE(group.submit(PartitionFrameSessionSnapshot(stale),encodePartitionDataFrame(frame)).status,PartitionFrameSubmitStatus::Unavailable);
        QVERIFY(group.valid());
        const auto bad=group.submit(session,QByteArray("invalid-prefix"));
        QCOMPARE(bad.status,PartitionFrameSubmitStatus::NodeProtocolError);
        QVERIFY(!store->cursor(c.partitionId));group.stop();
    }
    void sharedOwnersIsolateNodesAndKeepCreditsUntilResultsTaken() {
        SharedPartitionFrameBudget invalid;invalid.nodeTotalBytes=1;QVERIFY(!invalid.valid());
        SharedPartitionFrameBudget budget;budget.raw.partitionItems=1;budget.raw.nodeItems=2;
        SharedPartitionFrameWorkerGroup group(budget);QVERIFY(group.valid());
        auto plan1=buildLegacyPartitionPlan("project","revision","node",1,{{"point-0","binding-0","channel-0"}});
        auto plan2=buildLegacyPartitionPlan("project","revision","node-2",1,{{"point-0","binding-0","channel-0"}});
        QVERIFY(plan1);QVERIFY(plan2);
        auto store1=std::make_shared<PartitionedPointStore>(*plan1);
        auto store2=std::make_shared<PartitionedPointStore>(*plan2);
        QVERIFY(store1->openSession("instance",7));QVERIFY(store2->openSession("instance-2",7));
        QHash<QString,TrustedSnapshotBinding> bindings{{"point-0",{"binding-0","channel-0","iec104","singlePoint",1}}};
        QVERIFY(group.registerRoute(*plan1,bindings,{"project","revision","node",1},store1));
        QVERIFY(group.registerRoute(*plan2,bindings,{"project","revision","node-2",1},store2));
        QVERIFY(!group.registerRoute(*plan1,bindings,{"project","revision","node",1},store1));
        ForwardSessionGuard guard1;QVERIFY(open(guard1));
        ForwardHello h;h.nodeId="node-2";h.instanceId="instance-2";h.machineIdentityId="machine-2";h.mode=ForwardMode::Managed;h.appliedConfigRevision="revision";
        h.capabilities={"pointUpdateBatch","pointSnapshotCursor","capabilityNegotiationV1","partitionedPointStreamV1"};
        h.maxBatchBytes=1024*1024;h.supportedValueKinds={"singlePoint"};h.sourceProtocols={"iec104"};
        ForwardSessionGuard guard2;RegisteredForwardNode registered{"node-2","machine-2",true,true,{"project"}};
        QVERIFY(guard2.open(h,u"machine-2",registered,{"pointUpdateBatch"},{"singlePoint"},{"iec104"},{{"project","revision"}},7,{"partitionedPointStreamV1"}));
        const PartitionFrameSessionSnapshot session1(guard1),session2(guard2);
        auto makeFrame=[](const std::shared_ptr<PartitionedPointStore> &store,const RuntimePartitionPlan &plan,
                          QString node,QString instance,PartitionDataKind kind,QByteArray payload) {
            auto c=*store->cursor(plan.partitions[0].partitionId);PartitionDataFrame f;
            f.identity={"project","revision",node,instance,c.partitionId,c.planSha256,7,c.incarnation};
            f.kind=kind;f.sequence=42;f.payload=std::move(payload);return f;
        };
        auto first=makeFrame(store1,*plan1,"node","instance",PartitionDataKind::SnapshotBegin,begin(0));
        QCOMPARE(group.submit(session1,encodePartitionDataFrame(first)).status,PartitionFrameSubmitStatus::Accepted);
        QTRY_VERIFY_WITH_TIMEOUT(group.status().completed>=1,3000);
        QCOMPARE(group.status().items,1);
        first.kind=PartitionDataKind::SnapshotChunk;first.payload=chunk(0);
        QCOMPARE(group.submit(session1,encodePartitionDataFrame(first)).status,PartitionFrameSubmitStatus::PartitionResyncScheduled);
        auto rewrite=[](QByteArray input) {auto o=QJsonDocument::fromJson(input).object();o["nodeId"]="node-2";o["instanceId"]="instance-2";return encode(o);};
        auto second=makeFrame(store2,*plan2,"node-2","instance-2",PartitionDataKind::SnapshotBegin,rewrite(begin(0)));
        QCOMPARE(group.submit(session2,encodePartitionDataFrame(second)).status,PartitionFrameSubmitStatus::Accepted);
        QTRY_VERIFY_WITH_TIMEOUT(group.status().completed>=3,3000);
        const auto initial=group.takeResults();QCOMPARE(initial.size(),3);QCOMPARE(group.status().items,0);
        bool resync=false;for(const auto &r:initial)if(r.nodeId=="node"&&r.value.result.ack) {
            QCOMPARE(r.value.result.ack->kind,PartitionDataKind::ResyncAck);resync=true;
        }
        QVERIFY(resync);QCOMPARE(store2->cursor(plan2->partitions[0].partitionId)->incarnation,quint64(1));
        auto send=[&](PartitionDataKind kind,QByteArray payload) {
            second.kind=kind;second.payload=std::move(payload);
            QCOMPARE(group.submit(session2,encodePartitionDataFrame(second)).status,PartitionFrameSubmitStatus::Accepted);
            QTRY_VERIFY_WITH_TIMEOUT(group.status().completed>=1,3000);
            const auto replies=group.takeResults();QCOMPARE(replies.size(),1);QCOMPARE(replies[0].nodeId,QString("node-2"));
            QVERIFY(!replies[0].value.nodeProtocolError);
            if(kind==PartitionDataKind::SnapshotEnd||kind==PartitionDataKind::SyncBarrier)QVERIFY(replies[0].value.result.ack);
        };
        const auto secondChunk=rewrite(chunk(0));send(PartitionDataKind::SnapshotChunk,secondChunk);
        send(PartitionDataKind::SnapshotCursor,rewrite(cursor(0)));
        auto e=QJsonDocument::fromJson(rewrite(end(0))).object();const quint64 size=secondChunk.size();char prefix[8];
        for(int i=0;i<8;++i)prefix[i]=char((size>>(56-8*i))&255);
        QCryptographicHash digest(QCryptographicHash::Sha256);digest.addData(QByteArrayView(prefix,8));digest.addData(secondChunk);
        e["chunksSha256"]=QString::fromLatin1(digest.result().toHex());send(PartitionDataKind::SnapshotEnd,encode(e));
        QCOMPARE(store2->status().current,0);
        second.streamId="stream-0";second.snapshotId="snapshot-0";send(PartitionDataKind::SyncBarrier,{});
        QCOMPARE(store2->status().current,1);
        QCOMPARE(group.submit(session1,QByteArray("invalid-prefix")).status,PartitionFrameSubmitStatus::NodeProtocolError);
        QVERIFY(!store1->cursor(plan1->partitions[0].partitionId));QVERIFY(store2->cursor(plan2->partitions[0].partitionId));
        group.stop();
    }
    void sharedOwnerSkipsEmptyReservedPartitions() {
        SharedPartitionFrameWorkerGroup group;QVERIFY(group.valid());
        auto plan=buildLegacyPartitionPlan("project","revision","node",1,{{"point-0","binding-0","channel-0"}});QVERIFY(plan);
        plan->partitions.prepend({"0-reserved","channel-0",{}});QVERIFY(validateRuntimePartitionPlan(*plan));
        auto store=std::make_shared<PartitionedPointStore>(*plan);QVERIFY(store->openSession("instance",7));
        QCOMPARE(store->status().partitions,1);QCOMPARE(store->status().missing,1);
        QCOMPARE(store->versionVector().size(),1);
        QHash<QString,TrustedSnapshotBinding> bindings{{"point-0",{"binding-0","channel-0","iec104","singlePoint",1}}};
        QVERIFY(group.registerRoute(*plan,bindings,{"project","revision","node",1},store));
        ForwardSessionGuard guard;QVERIFY(open(guard));const PartitionFrameSessionSnapshot session(guard);
        const auto c=*store->cursor(plan->partitions[1].partitionId);
        PartitionDataFrame frame;frame.identity={"project","revision","node","instance",c.partitionId,c.planSha256,7,c.incarnation};
        frame.kind=PartitionDataKind::SnapshotBegin;frame.sequence=42;frame.payload=begin(0);
        QCOMPARE(group.submit(session,encodePartitionDataFrame(frame)).status,PartitionFrameSubmitStatus::Accepted);
        QTRY_VERIFY_WITH_TIMEOUT(group.status().completed>=1,3000);QCOMPARE(group.takeResults().size(),1);
        group.stop();
    }
    void sharedProtocolFailureCarriesSessionAndRoute() {
        SharedPartitionFrameWorkerGroup group;QVERIFY(group.valid());
        auto plan=buildLegacyPartitionPlan("project","revision","node",1,{{"point-0","binding-0","channel-0"}});QVERIFY(plan);
        auto store=std::make_shared<PartitionedPointStore>(*plan);QVERIFY(store->openSession("instance",7));
        QHash<QString,TrustedSnapshotBinding> bindings{{"point-0",{"binding-0","channel-0","iec104","singlePoint",1}}};
        QVERIFY(group.registerRoute(*plan,bindings,{"project","revision","node",4},store));
        QVERIFY(group.isCurrentRoute(u"node",4));QVERIFY(!group.isCurrentRoute(u"node",3));
        ForwardSessionGuard guard;QVERIFY(open(guard));const PartitionFrameSessionSnapshot session(guard);
        const auto partition=plan->partitions[0].partitionId.toLatin1();
        QByteArray malformed("PDP1",4);malformed.append(char(partition.size()));malformed.append(partition);malformed.append("{}");
        QCOMPARE(group.submit(session,malformed).status,PartitionFrameSubmitStatus::Accepted);
        QTRY_VERIFY_WITH_TIMEOUT(group.status().completed>=1,3000);
        const auto results=group.takeResults();QCOMPARE(results.size(),1);
        QVERIFY(results[0].value.nodeProtocolError);
        QCOMPARE(results[0].value.failureSessionEpoch,quint64(7));
        QCOMPARE(results[0].value.failureInstanceId,QString("instance"));
        QCOMPARE(results[0].value.failureRouteVersion,quint64(4));
        QVERIFY(!store->cursor(plan->partitions[0].partitionId));
        QVERIFY(group.retireFencedRoute(u"node"));QVERIFY(!group.isCurrentRoute(u"node",4));
        group.stop();
    }
    void sharedRouteReopensAfterPriorSessionDrains() {
        SharedPartitionFrameWorkerGroup group;QVERIFY(group.valid());
        auto plan=buildLegacyPartitionPlan("project","revision","node",1,{{"point-0","binding-0","channel-0"}});QVERIFY(plan);
        auto store=std::make_shared<PartitionedPointStore>(*plan);QVERIFY(store->openSession("instance",7));
        QHash<QString,TrustedSnapshotBinding> bindings{{"point-0",{"binding-0","channel-0","iec104","singlePoint",1}}};
        QVERIFY(group.registerRoute(*plan,bindings,{"project","revision","node",1},store));
        ForwardSessionGuard oldGuard;QVERIFY(open(oldGuard));const PartitionFrameSessionSnapshot oldSession(oldGuard);
        auto c=*store->cursor(plan->partitions[0].partitionId);
        PartitionDataFrame frame;frame.identity={"project","revision","node","instance",c.partitionId,c.planSha256,7,c.incarnation};
        frame.kind=PartitionDataKind::SnapshotBegin;frame.sequence=42;frame.payload=begin(0);
        QCOMPARE(group.submit(oldSession,encodePartitionDataFrame(frame)).status,PartitionFrameSubmitStatus::Accepted);
        QTRY_VERIFY_WITH_TIMEOUT(group.status().completed>=1,3000);
        group.fenceNode(u"node");
        QVERIFY(!group.prepareRouteForSession(u"node")); // even completed work retains its credit until drained
        QCOMPARE(group.takeResults().size(),1);
        QVERIFY(group.prepareRouteForSession(u"node"));
        QVERIFY(store->openSession("instance-2",8));
        ForwardHello h;h.nodeId="node";h.instanceId="instance-2";h.machineIdentityId="machine";h.mode=ForwardMode::Managed;h.appliedConfigRevision="revision";
        h.capabilities={"pointUpdateBatch","pointSnapshotCursor","capabilityNegotiationV1","partitionedPointStreamV1"};
        h.maxBatchBytes=1024*1024;h.supportedValueKinds={"singlePoint"};h.sourceProtocols={"iec104"};
        ForwardSessionGuard guard;RegisteredForwardNode registered{"node","machine",true,true,{"project"}};
        QVERIFY(guard.open(h,u"machine",registered,{"pointUpdateBatch"},{"singlePoint"},{"iec104"},{{"project","revision"}},8,{"partitionedPointStreamV1"}));
        const PartitionFrameSessionSnapshot session(guard);
        QCOMPARE(group.submit(oldSession,encodePartitionDataFrame(frame)).status,PartitionFrameSubmitStatus::Unavailable);
        c=*store->cursor(c.partitionId);frame.identity.instanceId="instance-2";frame.identity.sessionEpoch=8;frame.identity.incarnation=c.incarnation;
        auto rewrite=[](QByteArray input){auto o=QJsonDocument::fromJson(input).object();o["instanceId"]="instance-2";return encode(o);};
        frame.payload=rewrite(begin(0));
        QCOMPARE(group.submit(session,encodePartitionDataFrame(frame)).status,PartitionFrameSubmitStatus::Accepted);
        QTRY_VERIFY_WITH_TIMEOUT(group.status().completed>=1,3000);
        const auto result=group.takeResults();QCOMPARE(result.size(),1);
        QCOMPARE(result[0].value.result.outcome,PartitionFrameResult::Outcome::Accepted);
        QVERIFY(!result[0].value.nodeProtocolError);QCOMPARE(store->status().current,0);
        group.stop();
    }
    void sharedOwnersExpireIncompleteSnapshots() {
        SharedPartitionFrameBudget budget;budget.staging.snapshotTimeoutMs=1000;
        SharedPartitionFrameWorkerGroup group(budget);QVERIFY(group.valid());
        auto plan=buildLegacyPartitionPlan("project","revision","node",1,{{"point-0","binding-0","channel-0"}});QVERIFY(plan);
        auto store=std::make_shared<PartitionedPointStore>(*plan);QVERIFY(store->openSession("instance",7));
        QHash<QString,TrustedSnapshotBinding> bindings{{"point-0",{"binding-0","channel-0","iec104","singlePoint",1}}};
        QVERIFY(group.registerRoute(*plan,bindings,{"project","revision","node",1},store));
        ForwardSessionGuard guard;QVERIFY(open(guard));const PartitionFrameSessionSnapshot session(guard);
        auto cursor=*store->cursor(plan->partitions[0].partitionId);
        PartitionDataFrame frame;frame.identity={"project","revision","node","instance",cursor.partitionId,cursor.planSha256,7,cursor.incarnation};
        frame.kind=PartitionDataKind::SnapshotBegin;frame.sequence=42;frame.payload=begin(0);
        QCOMPARE(group.submit(session,encodePartitionDataFrame(frame)).status,PartitionFrameSubmitStatus::Accepted);
        QTRY_VERIFY_WITH_TIMEOUT(group.status().completed>=1,3000);QCOMPARE(group.takeResults().size(),1);
        QTRY_VERIFY_WITH_TIMEOUT(group.status().completed>=1,3000);
        const auto timedOut=group.takeResults();QCOMPARE(timedOut.size(),1);
        QVERIFY(timedOut[0].value.result.ack);QCOMPARE(timedOut[0].value.result.ack->kind,PartitionDataKind::ResyncAck);
        QCOMPARE(store->cursor(cursor.partitionId)->incarnation,cursor.incarnation+1);
        group.stop();
    }
    void sharedOwnerFencesOldWritesBeforeReregisteringNode() {
        SharedPartitionFrameWorkerGroup group;QVERIFY(group.valid());
        auto plan=buildLegacyPartitionPlan("project","revision","node",1,{{"point-0","binding-0","channel-0"}});QVERIFY(plan);
        auto oldStore=std::make_shared<PartitionedPointStore>(*plan);QVERIFY(oldStore->openSession("instance",7));
        QHash<QString,TrustedSnapshotBinding> bindings{{"point-0",{"binding-0","channel-0","iec104","singlePoint",1}}};
        QVERIFY(group.registerRoute(*plan,bindings,{"project","revision","node",1},oldStore));
        ForwardSessionGuard oldGuard;QVERIFY(open(oldGuard));const PartitionFrameSessionSnapshot oldSession(oldGuard);
        auto c=*oldStore->cursor(plan->partitions[0].partitionId);
        PartitionDataFrame old;old.identity={"project","revision","node","instance",c.partitionId,c.planSha256,7,c.incarnation};old.sequence=42;
        auto sendOld=[&](PartitionDataKind kind,QByteArray payload) {
            old.kind=kind;old.payload=std::move(payload);
            QCOMPARE(group.submit(oldSession,encodePartitionDataFrame(old)).status,PartitionFrameSubmitStatus::Accepted);
            QTRY_VERIFY_WITH_TIMEOUT(group.status().completed>=1,3000);QCOMPARE(group.takeResults().size(),1);
        };
        sendOld(PartitionDataKind::SnapshotBegin,begin(0));sendOld(PartitionDataKind::SnapshotChunk,chunk(0));
        sendOld(PartitionDataKind::SnapshotCursor,cursor(0));
        old.kind=PartitionDataKind::SnapshotEnd;old.payload=end(0);
        QCOMPARE(group.submit(oldSession,encodePartitionDataFrame(old)).status,PartitionFrameSubmitStatus::Accepted);
        group.fenceNode(u"node");QVERIFY(!oldStore->cursor(c.partitionId));
        QVERIFY(!group.retireFencedRoute(u"node"));
        auto newStore=std::make_shared<PartitionedPointStore>(*plan);QVERIFY(newStore->openSession("instance-2",8));
        QVERIFY(!group.registerRoute(*plan,bindings,{"project","revision","node",2},newStore));
        QTRY_VERIFY_WITH_TIMEOUT(group.status().completed>=1,3000);
        const auto stale=group.takeResults();QCOMPARE(stale.size(),1);QVERIFY(!stale[0].value.result.ack);
        QTRY_VERIFY_WITH_TIMEOUT(group.retireFencedRoute(u"node"),3000);
        QVERIFY(!group.registerRoute(*plan,bindings,{"project","revision","node",1},newStore));
        QVERIFY(!group.registerRoute(*plan,bindings,{"project","revision","node",2},oldStore));
        QVERIFY(group.registerRoute(*plan,bindings,{"project","revision","node",2},newStore));
        QCOMPARE(group.submit(oldSession,encodePartitionDataFrame(old)).status,PartitionFrameSubmitStatus::Unavailable);
        ForwardHello h;h.nodeId="node";h.instanceId="instance-2";h.machineIdentityId="machine";h.mode=ForwardMode::Managed;h.appliedConfigRevision="revision";
        h.capabilities={"pointUpdateBatch","pointSnapshotCursor","capabilityNegotiationV1","partitionedPointStreamV1"};
        h.maxBatchBytes=1024*1024;h.supportedValueKinds={"singlePoint"};h.sourceProtocols={"iec104"};
        ForwardSessionGuard guard;RegisteredForwardNode registered{"node","machine",true,true,{"project"}};
        QVERIFY(guard.open(h,u"machine",registered,{"pointUpdateBatch"},{"singlePoint"},{"iec104"},{{"project","revision"}},8,{"partitionedPointStreamV1"}));
        const PartitionFrameSessionSnapshot session(guard);c=*newStore->cursor(c.partitionId);
        PartitionDataFrame frame;frame.identity={"project","revision","node","instance-2",c.partitionId,c.planSha256,8,c.incarnation};frame.sequence=42;
        auto rewrite=[](QByteArray input){auto o=QJsonDocument::fromJson(input).object();o["instanceId"]="instance-2";return encode(o);};
        auto send=[&](PartitionDataKind kind,QByteArray payload){frame.kind=kind;frame.payload=std::move(payload);
            QCOMPARE(group.submit(session,encodePartitionDataFrame(frame)).status,PartitionFrameSubmitStatus::Accepted);
            QTRY_VERIFY_WITH_TIMEOUT(group.status().completed>=1,3000);const auto out=group.takeResults();QCOMPARE(out.size(),1);
            if(kind==PartitionDataKind::SnapshotEnd||kind==PartitionDataKind::SyncBarrier)QVERIFY(out[0].value.result.ack);};
        send(PartitionDataKind::SnapshotBegin,rewrite(begin(0)));const auto chunk2=rewrite(chunk(0));send(PartitionDataKind::SnapshotChunk,chunk2);
        send(PartitionDataKind::SnapshotCursor,rewrite(cursor(0)));auto e=QJsonDocument::fromJson(rewrite(end(0))).object();
        const quint64 size=chunk2.size();char prefix[8];for(int i=0;i<8;++i)prefix[i]=char((size>>(56-8*i))&255);
        QCryptographicHash digest(QCryptographicHash::Sha256);digest.addData(QByteArrayView(prefix,8));digest.addData(chunk2);
        e["chunksSha256"]=QString::fromLatin1(digest.result().toHex());send(PartitionDataKind::SnapshotEnd,encode(e));
        QCOMPARE(newStore->status().current,0);frame.streamId="stream-0";frame.snapshotId="snapshot-0";
        send(PartitionDataKind::SyncBarrier,{});QCOMPARE(newStore->status().current,1);QCOMPARE(oldStore->status().current,0);
        group.stop();
    }
};
QTEST_GUILESS_MAIN(PartitionFrameReceiverTest)
#include "test_partition_frame_receiver.moc"
