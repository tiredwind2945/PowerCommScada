#include "integration/scada/managedconfigservice.h"
#include "powercommscada/integration/forward/ConfigPublication.h"
#include <QSignalSpy>
#include "powercommscada/integration/forward/RuntimeModelBuilder.h"
#include "powercommscada/integration/forward/PartitionFrameReceiver.h"
#include "powercommscada/integration/forward/SharedPartitionFrameWorkerGroup.h"
#include <powercomm/forwardmodel/RuntimeBundleModel.h>
#include "integration/scada/managedpointsource.h"
#include "integration/scada/partitionedpointjournal.h"
#include "integration/scada/partitionedpointsender.h"
#include "integration/scada/runtimebundlestore.h"
#include <QTemporaryDir>
#include <QFile>
#include <QDir>
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QElapsedTimer>
#include <QTest>
using namespace PowerComm::ForwardWire;
using namespace powercommscada::integration::forward_;
using namespace PowerCommForwarder::Scada;
namespace {
class BundleEndpoint final:public PowerComm::App::IProtocolEndpoint {
public:
    explicit BundleEndpoint(PowerComm::App::ChannelId id):m_id(std::move(id)){}
    PowerComm::App::ChannelId channelId()const override{return m_id;}
    PowerComm::App::EndpointCapabilities capabilities()const override{return {true,true,true,true,1,true};}
    PowerComm::App::AppStatus start()override{publishState(PowerComm::App::ChannelState::Running);return PowerComm::App::AppStatus::success();}
    PowerComm::App::AppStatus stop()override{publishState(PowerComm::App::ChannelState::Stopped);return PowerComm::App::AppStatus::success();}
    PowerComm::App::AppStatus submit(const PowerComm::App::EndpointRequest &)override{return PowerComm::App::AppStatus::success();}
    void cancel(PowerComm::App::RequestId)override{}
private:PowerComm::App::ChannelId m_id;
};
class BundleFactory final:public PowerComm::App::EndpointFactory {
public:
    PowerComm::App::AppResult<std::unique_ptr<PowerComm::App::IProtocolEndpoint>> create(
        const PowerComm::App::ChannelDefinition &c,const QVector<PowerComm::App::PointBinding>&,
        const PowerComm::App::ResolvedProjectResources&)override{
        return PowerComm::App::AppResult<std::unique_ptr<PowerComm::App::IProtocolEndpoint>>::success(std::make_unique<BundleEndpoint>(c.id));
    }
};
RuntimeModelSource source(int count, int channels)
{
    RuntimeModelSource result; result.projectId = "project";
    for (int i = 0; i < channels; ++i) {
        RuntimeIec104ChannelSource c;
        c.channelId = QString("c-%1").arg(i); c.name = c.channelId; c.nodeId = "node";
        c.protocolId = "iec104"; c.enabled = true; c.configured = true; c.acquisitionRole = true;
        c.remoteAddress = "127.0.0.1"; c.port = quint16(2404 + i); c.commonAddress = 1;
        c.stationTimeZone = "UTC";
        result.channels.append(c);
    }
    for (int i = 0; i < count; ++i) {
        RuntimePointSource p;
        p.pointId = QString("p-%1").arg(i, 6, 10, QChar('0')); p.name = p.pointId;
        p.type = RuntimePointType::SinglePoint;
        p.inputs.append({QString("b-%1").arg(i), result.channels[i % channels].channelId,
                         quint32(i / channels + 1), 1, true});
        result.points.append(p);
    }
    return result;
}
auto build(const RuntimeModelSource &value, QString *error)
{
    // These fixtures exercise the original partition protocol; the builder's
    // current default opts into compact snapshots for extended partitions.
    return FrameworkAppRuntimeModelBuilder{}.buildRealtimeBundle(
        value, u"revision", 1, u"node", nullptr, error, RuntimePartitionLimits::PointsPerPartition);
}
}
class PartitionedJournalTest : public QObject {
    Q_OBJECT
private slots:
    void extendedPartitionTransfersCompactSnapshot()
    {
        using namespace powercommscada::realtime;
        using namespace PowerComm::App;
        QString error;
        const int count=qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_EXTENDED_POINTS")==100000?100000:10000;
        const auto bundle=FrameworkAppRuntimeModelBuilder{}.buildRealtimeBundle(source(count,1),u"revision",1,u"node",nullptr,&error,100000);
        QVERIFY2(bundle,qPrintable(error));const auto decoded=PowerComm::ForwardModel::decodeRuntimeBundleModel(*bundle,&error);
        QVERIFY2(decoded,qPrintable(error));QCOMPARE(decoded->plan.partitions.size(),1);
        QHash<QString,PointBinding> bindings;QHash<QString,PointStoreEvent> latest;QHash<QString,TrustedSnapshotBinding> trusted;
        quint64 sequence=0;
        for(const auto &binding:decoded->model.bindings){
            bindings.insert(binding.pointId.value,binding);
            PointStoreEvent event;event.sequence=++sequence;event.current.pointId=binding.pointId;event.current.value=true;
            event.current.quality.validity=PowerComm::App::Validity::Good;event.current.quality.protocolRawCode=QByteArray(1,char(0));
            event.current.receiveTimestamp.absoluteUtc=QDateTime::currentDateTimeUtc();event.propagation.originBindingId=binding.id;
            event.propagation.originChannelId=binding.channelId;event.propagation.originGeneration=1;latest.insert(binding.pointId.value,event);
            trusted.insert(binding.pointId.value,{binding.id.value,binding.channelId.value,"iec104","singlePoint",1});
        }
        PartitionedJournalBudget journalBudget;
        journalBudget.maxSnapshotBytes=(count==100000?128:32)*1024*1024;journalBudget.inFlightBytes=(count==100000?256:64)*1024*1024;
        journalBudget.partitionUpdates=100000;journalBudget.nodeUpdates=100000;
        journalBudget.partitionBytes=64*1024*1024;journalBudget.nodeBytes=128*1024*1024;QVERIFY(journalBudget.valid());
        PartitionedPointSender rejected;QVERIFY(!rejected.begin(decoded->plan,"instance",7,bindings,sequence,latest,journalBudget,{},&error));
        PartitionedPointSender sender;QVERIFY2(sender.begin(decoded->plan,"instance",7,bindings,sequence,latest,journalBudget,{},&error,true),qPrintable(error));
        auto store=std::make_shared<PartitionedPointStore>(decoded->plan);QVERIFY(store->openSession("instance",7));
        GlobalPartitionWriterBudget writerBudget;
        if(count==100000){writerBudget.perNode.partitionBytes=128*1024*1024;writerBudget.perNode.nodeBytes=256*1024*1024;writerBudget.globalBytes=512*1024*1024;}
        GlobalPartitionWriterPool pool(writerBudget);PartitionWriterRoute route{"project","revision","node",1};QVERIFY(pool.installRoute(route,store));
        PartitionFrameBudget receiverBudget;receiverBudget.partitionBytes=(count==100000?256:32)*1024*1024;receiverBudget.nodeBytes=(count==100000?512:64)*1024*1024;
        PartitionFrameReceiver receiver(decoded->plan,trusted,route,store,pool,receiverBudget);QVERIFY(receiver.valid());
        std::unique_ptr<SharedPartitionFrameWorkerGroup> shared;
        if(qEnvironmentVariableIsSet("POWERCOMMSCADA_TEST_SHARED_ROUTE")) {
            SharedPartitionFrameBudget budget=SharedPartitionFrameBudget::extendedSnapshots();
            QVERIFY(budget.valid());QCOMPARE(budget.maximumNodes,qsizetype(16));
            shared=std::make_unique<SharedPartitionFrameWorkerGroup>(budget);QVERIFY(shared->valid());
            QVERIFY(shared->registerRoute(decoded->plan,trusted,route,store));
        }
        powercommscada::integration::forward_::ForwardHello hello;hello.nodeId="node";hello.instanceId="instance";hello.machineIdentityId="machine";
        hello.mode=powercommscada::integration::forward_::ForwardMode::Managed;
        hello.appliedConfigRevision="revision";hello.maxBatchBytes=1024*1024;
        hello.capabilities={"pointUpdateBatch","pointSnapshotCursor","capabilityNegotiationV1","partitionedPointStreamV1","pointSnapshotCompactV2"};
        hello.supportedValueKinds={"singlePoint"};hello.sourceProtocols={"iec104"};
        RegisteredForwardNode node{"node","machine",true,true,{"project"}};ForwardSessionGuard guard;
        QVERIFY(guard.open(hello,u"machine",node,{"pointUpdateBatch"},{"singlePoint"},{"iec104"},{{"project","revision"}},7,{"partitionedPointStreamV1","pointSnapshotCompactV2"}));
        const PartitionFrameSessionSnapshot session(guard);int barriers=0;bool compactSeen=false;
        for(int i=0;i<count/64+100&&barriers==0;++i){
            const qint64 now=qint64(i)*1000+1;
            const auto offer=sender.next(now,&error);QVERIFY2(offer,qPrintable(error));const auto frame=decodePartitionDataFrame(offer->encoded);QVERIFY(frame);
            if(frame->kind==PartitionDataKind::SnapshotCursor)compactSeen=QJsonDocument::fromJson(frame->payload).object()["schemaVersion"]==QJsonValue(2);
            PartitionFrameResult result;
            if(shared){
                const auto submission=shared->submit(session,offer->encoded);QCOMPARE(submission.status,PartitionFrameSubmitStatus::Accepted);
                QVector<SharedPartitionFrameResult> rows;
                for(int wait=0;wait<2000&&rows.isEmpty();++wait){rows=shared->takeResults();if(rows.isEmpty())QTest::qWait(10);}
                QCOMPARE(rows.size(),1);QVERIFY(!rows.first().value.nodeProtocolError);QCOMPARE(rows.first().value.ticket,submission.ticket);
                result=rows.first().value.result;
            }else result=receiver.receive(*frame,session,now);
            if(i==0){QVERIFY(result.ack);QCOMPARE(result.ack->kind,PartitionDataKind::SnapshotProgressAck);
                QVERIFY(!sender.next(now,&error));QVERIFY(sender.receive(*result.ack,now,latest));}
            QVERIFY(sender.completed(offer->ticket,true,now));
            if(!shared&&result.outcome==PartitionFrameResult::Outcome::Pending){QVector<GlobalPartitionWriteResult> rows;
                for(int wait=0;wait<1000&&rows.isEmpty();++wait){rows=pool.takeResults();if(rows.isEmpty())QTest::qWait(10);}
                QCOMPARE(rows.size(),1);result=receiver.completed(rows.first(),session);QVERIFY(result.ack);}
            if(result.ack){if(result.ack->kind==PartitionDataKind::SyncBarrierAck)++barriers;QVERIFY(sender.receive(*result.ack,now,latest));}
            QVERIFY(result.outcome==PartitionFrameResult::Outcome::Accepted||result.outcome==PartitionFrameResult::Outcome::Duplicate);
        }
        QVERIFY(compactSeen);QCOMPARE(barriers,1);QVERIFY(store->captureReadiness().allReady());
        const auto read=store->read({QStringLiteral("p-%1").arg(count-1,6,10,QChar('0'))});QVERIFY(read);QVERIFY(read->points.first().value.has_value());
    }
    void senderAndReceiverApplyBeforeAcknowledgement()
    {
        using namespace powercommscada::realtime;
        using CenterHello = powercommscada::integration::forward_::ForwardHello;
        using CenterMode = powercommscada::integration::forward_::ForwardMode;
        QString error; const auto bundle=build(source(4,2),&error);QVERIFY2(bundle,qPrintable(error));
        const auto decoded=PowerComm::ForwardModel::decodeRuntimeBundleModel(*bundle,&error);QVERIFY(decoded);
        PowerComm::App::ProjectRuntime runtime;QVERIFY(runtime.load(decoded->model,{}));
        ManagedPointSource pointSource;QVERIFY(pointSource.attach(&runtime,&decoded->plan));
        auto update=[&](const QString &id,bool value) {
            const auto binding=pointSource.bindings().value(id);
            PowerComm::App::PointValue point;point.pointId=binding.pointId;point.value=value;
            point.quality.validity=PowerComm::App::Validity::Good;point.quality.protocolRawCode=QByteArray(1,char(0));
            point.receiveTimestamp.absoluteUtc=QDateTime::currentDateTimeUtc();
            PowerComm::App::PropagationContext origin;origin.originBindingId=binding.id;
            origin.originChannelId=binding.channelId;origin.originGeneration=1;
            QVERIFY(runtime.pointStore()->update(point,origin));
        };
        for(const auto &point:decoded->model.points)update(point.id.value,false);
        QTRY_COMPARE(pointSource.latest().size(),4);
        PartitionedPointSender sender;
        QVERIFY(sender.begin(decoded->plan,"instance",7,pointSource.bindings(),pointSource.lastStoreSequence(),pointSource.latest()));
        QObject::connect(&pointSource,&ManagedPointSource::projectedObserved,&pointSource,
            [&](const auto &event){QVERIFY(sender.observe(event));});
        auto store=std::make_shared<PartitionedPointStore>(decoded->plan);QVERIFY(store->openSession("instance",7));
        GlobalPartitionWriterPool pool;PartitionWriterRoute route{"project","revision","node",1};
        QVERIFY(pool.installRoute(route,store));
        QHash<QString,TrustedSnapshotBinding> bindings;
        for(const auto &part:decoded->plan.partitions)for(const auto &point:part.points)
            bindings.insert(point.pointId,{point.bindingId,part.channelId,"iec104","singlePoint",1});
        PartitionFrameReceiver receiver(decoded->plan,bindings,route,store,pool);QVERIFY(receiver.valid());
        CenterHello hello;hello.nodeId="node";hello.instanceId="instance";hello.machineIdentityId="machine";
        hello.mode=CenterMode::Managed;hello.appliedConfigRevision="revision";hello.maxBatchBytes=1024*1024;
        hello.capabilities={"pointUpdateBatch","pointSnapshotCursor","capabilityNegotiationV1","partitionedPointStreamV1"};
        hello.supportedValueKinds={"singlePoint"};hello.sourceProtocols={"iec104"};
        RegisteredForwardNode node{"node","machine",true,true,{"project"}};
        ForwardSessionGuard guard;
        QVERIFY(guard.open(hello,u"machine",node,{"pointUpdateBatch"},{"singlePoint"},{"iec104"},
                           {{"project","revision"}},7,{"partitionedPointStreamV1"}));
        const PartitionFrameSessionSnapshot session(guard);
        int snapshots=0,barriers=0,deltas=0; qint64 now=1;
        auto transfer=[&]() -> bool {
            ++now;const auto offer=sender.next(now,&error);if(!offer)return false;
            const auto frame=decodePartitionDataFrame(offer->encoded);if(!frame)return false;
            auto result=receiver.receive(*frame,session,now);
            if(!sender.completed(offer->ticket,true,now))return false;
            if(result.outcome==PartitionFrameResult::Outcome::Pending) {
                QVector<GlobalPartitionWriteResult> rows;
                for(int i=0;i<300&&rows.isEmpty();++i){rows=pool.takeResults();if(rows.isEmpty())QTest::qWait(10);}
                if(rows.size()!=1)return false;
                result=receiver.completed(rows.first(),session);
                if(!result.ack)return false;
            }
            if(result.ack) {
                if(result.ack->kind==PartitionDataKind::SnapshotAck)++snapshots;
                if(result.ack->kind==PartitionDataKind::DeltaAck)++deltas;
                if(result.ack->kind==PartitionDataKind::SyncBarrierAck)++barriers;
                if(!sender.receive(*result.ack,now,pointSource.latest()))return false;
            }
            return result.outcome==PartitionFrameResult::Outcome::Accepted
                || result.outcome==PartitionFrameResult::Outcome::Duplicate;
        };
        for(int i=0;i<40&&barriers<2;++i)QVERIFY2(transfer(),qPrintable(error));
        QCOMPARE(snapshots,2);QCOMPARE(barriers,2);QCOMPARE(store->status().current,2);
        update(decoded->model.points[0].id.value,true);QTRY_COMPARE(sender.status().pendingUpdates,1);
        QVERIFY2(transfer(),qPrintable(error));QCOMPARE(deltas,1);QCOMPARE(store->status().current,2);
        const auto values=store->read({decoded->model.points[0].id.value});QVERIFY(values);
        QVERIFY(values->points[0].value.has_value());
        QVERIFY(std::holds_alternative<bool>(values->points[0].value->value));
        QCOMPARE(std::get<bool>(values->points[0].value->value),true);
        QCOMPARE(sender.status().pendingUpdates,0);
        update(decoded->model.points[0].id.value,false);QTRY_COMPARE(sender.status().pendingUpdates,1);
        ++now;const auto damaged=sender.next(now,&error);QVERIFY2(damaged,qPrintable(error));
        const auto sent=decodePartitionDataFrame(damaged->encoded);QVERIFY(sent);
        QCOMPARE(sent->kind,PartitionDataKind::Delta);QVERIFY(sender.completed(damaged->ticket,true,now));
        PartitionDataFrame badAck;badAck.identity=sent->identity;badAck.kind=PartitionDataKind::DeltaAck;
        badAck.sequence=sent->sequence;badAck.receiptSha256=QByteArray(64,'a');
        QVERIFY(sender.receive(badAck,now,pointSource.latest()));QCOMPARE(sender.status().resynchronizing,1);
        ++now;const auto resync=sender.next(now,&error);QVERIFY2(resync,qPrintable(error));
        const auto request=decodePartitionDataFrame(resync->encoded);QVERIFY(request);
        QCOMPARE(request->kind,PartitionDataKind::Resync);
        const auto response=receiver.receive(*request,session,now);
        QCOMPARE(response.outcome,PartitionFrameResult::Outcome::ResyncRequired);QVERIFY(response.ack);
        QCOMPARE(store->status().current,1);
        QVERIFY(sender.completed(resync->ticket,true,now));QVERIFY(sender.receive(*response.ack,now,pointSource.latest()));
        for(int i=0;i<20&&store->status().current<2;++i)QVERIFY2(transfer(),qPrintable(error));
        QCOMPARE(store->status().current,2);
        const auto restored=store->read({decoded->model.points[0].id.value});QVERIFY(restored);
        QVERIFY(restored->points[0].value.has_value());QCOMPARE(std::get<bool>(restored->points[0].value->value),false);
    }
    void recoverySnapshotMakesProgressAlongsideLivePartitions()
    {
        QString error;
        const auto bundle=build(source(80,80),&error);QVERIFY2(bundle,qPrintable(error));
        const auto decoded=PowerComm::ForwardModel::decodeRuntimeBundleModel(*bundle,&error);QVERIFY(decoded);
        PowerComm::App::ProjectRuntime runtime;QVERIFY(runtime.load(decoded->model,{}));
        ManagedPointSource pointSource;QVERIFY(pointSource.attach(&runtime,&decoded->plan));
        auto update=[&](const QString &id,bool value){
            const auto binding=pointSource.bindings().value(id);
            PowerComm::App::PointValue point;point.pointId=binding.pointId;point.value=value;
            point.quality.validity=PowerComm::App::Validity::Good;point.quality.protocolRawCode=QByteArray(1,char(0));
            point.receiveTimestamp.absoluteUtc=QDateTime::currentDateTimeUtc();
            PowerComm::App::PropagationContext origin;origin.originBindingId=binding.id;
            origin.originChannelId=binding.channelId;origin.originGeneration=1;
            QVERIFY(runtime.pointStore()->update(point,origin));
        };
        for(const auto &point:decoded->model.points)update(point.id.value,false);
        QTRY_COMPARE(pointSource.latest().size(),80);
        PartitionedPointSender sender;PartitionSenderBudget budget;budget.timeoutMs=10000;
        QVERIFY(sender.begin(decoded->plan,"instance",7,pointSource.bindings(),pointSource.lastStoreSequence(),pointSource.latest(),{},budget));
        connect(&pointSource,&ManagedPointSource::projectedObserved,&pointSource,[&](const auto &event){QVERIFY(sender.observe(event));});
        auto acknowledge=[&](const PartitionDataFrame &frame,const QByteArray &encoded,qint64 now){
            PartitionDataFrame ack;ack.identity=frame.identity;ack.sequence=frame.sequence;
            if(frame.kind==PartitionDataKind::Resync){ack.kind=PartitionDataKind::ResyncAck;++ack.identity.incarnation;}
            else if(frame.kind==PartitionDataKind::SnapshotEnd)ack.kind=PartitionDataKind::SnapshotAck;
            else if(frame.kind==PartitionDataKind::Delta)ack.kind=PartitionDataKind::DeltaAck;
            else if(frame.kind==PartitionDataKind::SyncBarrier){ack.kind=PartitionDataKind::SyncBarrierAck;ack.streamId=frame.streamId;ack.snapshotId=frame.snapshotId;}
            else return true;
            if(frame.kind!=PartitionDataKind::Resync)ack.receiptSha256=QCryptographicHash::hash(frame.kind==PartitionDataKind::SyncBarrier?encoded:frame.payload,QCryptographicHash::Sha256).toHex();
            return sender.receive(ack,now,pointSource.latest());
        };
        int ready=0;
        for(int i=0;i<500&&ready<80;++i){
            const auto offer=sender.next(1,&error);QVERIFY2(offer,qPrintable(error));
            const auto frame=decodePartitionDataFrame(offer->encoded);QVERIFY(frame);
            QVERIFY(sender.completed(offer->ticket,true,1));QVERIFY(acknowledge(*frame,offer->encoded,1));
            if(frame->kind==PartitionDataKind::SyncBarrier)++ready;
        }
        QCOMPARE(ready,80);
        for(const auto &point:decoded->model.points)update(point.id.value,true);
        QTRY_COMPARE(sender.status().pendingUpdates,80);
        const auto failed=sender.next(2,&error);QVERIFY(failed);
        const auto damaged=decodePartitionDataFrame(failed->encoded);QVERIFY(damaged);QCOMPARE(damaged->kind,PartitionDataKind::Delta);
        const auto recovering=damaged->identity.partitionId;
        QVERIFY(sender.completed(failed->ticket,false,2));
        int liveProgress=0;bool restored=false;
        // Each competing live ACK takes 500 ms. A recovering partition must
        // complete its bounded snapshot/barrier without one full 79-node lap
        // between frames, while healthy partitions still get service.
        for(int i=0;i<16&&!restored;++i){
            const qint64 now=3+i*500;
            const auto offer=sender.next(now,&error);QVERIFY2(offer,qPrintable(error));
            const auto frame=decodePartitionDataFrame(offer->encoded);QVERIFY(frame);
            QVERIFY(sender.completed(offer->ticket,true,now));QVERIFY(acknowledge(*frame,offer->encoded,now));
            if(frame->identity.partitionId!=recovering&&frame->kind==PartitionDataKind::Delta)++liveProgress;
            if(frame->identity.partitionId==recovering&&frame->kind==PartitionDataKind::SyncBarrier)restored=true;
        }
        QVERIFY(restored);QVERIFY(liveProgress>0);QCOMPARE(sender.status().resynchronizations,quint64(1));
    }
    void senderIsolatesStalledPartitionAndRequiresMatchingBarrier()
    {
        QString error;
        auto bundle = build(source(4, 2), &error); QVERIFY2(bundle, qPrintable(error));
        auto decoded = PowerComm::ForwardModel::decodeRuntimeBundleModel(*bundle, &error); QVERIFY(decoded);
        PowerComm::App::ProjectRuntime runtime; QVERIFY(runtime.load(decoded->model, {}));
        ManagedPointSource pointSource; QVERIFY(pointSource.attach(&runtime, &decoded->plan));
        auto update = [&](const QString &id, bool value) {
            const auto binding = pointSource.bindings().value(id);
            PowerComm::App::PointValue point; point.pointId = binding.pointId; point.value = value;
            point.quality.validity = PowerComm::App::Validity::Good;
            point.quality.protocolRawCode = QByteArray(1, char(0));
            point.receiveTimestamp.absoluteUtc = QDateTime::currentDateTimeUtc();
            PowerComm::App::PropagationContext origin;
            origin.originBindingId = binding.id; origin.originChannelId = binding.channelId; origin.originGeneration = 1;
            QVERIFY(runtime.pointStore()->update(point, origin));
        };
        for (const auto &p : decoded->model.points) update(p.id.value, false);
        QTRY_COMPARE(pointSource.latest().size(), 4);
        PartitionedPointSender sender;
        PartitionSenderBudget limits; limits.maxFrameBytes = 8192; limits.timeoutMs = 1000;
        QVERIFY2(sender.begin(decoded->plan,"instance",7,pointSource.bindings(),pointSource.lastStoreSequence(),
                              pointSource.latest(),{},limits,&error),qPrintable(error));
        QObject::connect(&pointSource, &ManagedPointSource::projectedObserved, &pointSource,
                         [&](const auto &event) { QVERIFY2(sender.observe(event, &error), qPrintable(error)); });
        const QString blocked = decoded->plan.partitions[0].partitionId;
        const QString healthy = decoded->plan.partitions[1].partitionId;
        bool blockedEnd = false, healthyBarrier = false, catchupDelta = false, injected = false;
        quint64 oldTicket = 0;
        auto receipt = [](const PartitionDataFrame &f, const QByteArray &encoded) {
            PartitionDataFrame ack; ack.identity = f.identity; ack.sequence = f.sequence;
            if (f.kind == PartitionDataKind::SnapshotEnd) ack.kind = PartitionDataKind::SnapshotAck;
            else if (f.kind == PartitionDataKind::Delta) ack.kind = PartitionDataKind::DeltaAck;
            else { ack.kind = PartitionDataKind::SyncBarrierAck; ack.streamId = f.streamId; ack.snapshotId = f.snapshotId; }
            ack.receiptSha256 = QCryptographicHash::hash(f.kind == PartitionDataKind::SyncBarrier ? encoded : f.payload,
                                                        QCryptographicHash::Sha256).toHex();
            return ack;
        };
        for (int i = 0; i < 30 && !healthyBarrier; ++i) {
            const auto offer = sender.next(1, &error); QVERIFY2(offer,qPrintable(error));
            if (!oldTicket) oldTicket = offer->ticket;
            QVERIFY(offer->encoded.size() + 4 <= limits.maxFrameBytes);
            const auto frame = decodePartitionDataFrame(offer->encoded); QVERIFY(frame);
            QVERIFY(sender.completed(offer->ticket,true,1));
            if (frame->kind == PartitionDataKind::SnapshotBegin && frame->identity.partitionId == healthy && !injected) {
                injected = true; update(decoded->plan.partitions[1].points[0].pointId,true);
                QTRY_COMPARE(sender.status().pendingUpdates,1);
            }
            if (frame->kind == PartitionDataKind::SnapshotEnd && frame->identity.partitionId == blocked) {
                blockedEnd = true; continue;
            }
            if (frame->kind == PartitionDataKind::SnapshotEnd || frame->kind == PartitionDataKind::SyncBarrier
                || frame->kind == PartitionDataKind::Delta) {
                auto ack = receipt(*frame, offer->encoded);
                if (frame->kind == PartitionDataKind::Delta) {
                    QCOMPARE(frame->identity.partitionId,healthy); catchupDelta = true;
                }
                if (frame->kind == PartitionDataKind::SyncBarrier) {
                    QVERIFY(catchupDelta); QCOMPARE(frame->sequence,quint64(2));
                    healthyBarrier = frame->identity.partitionId == healthy;
                }
                QVERIFY(sender.receive(ack,1,pointSource.latest()));
            }
        }
        QVERIFY(blockedEnd); QVERIFY(healthyBarrier); QCOMPARE(sender.status().inFlightFrames,1);
        const auto healthyPoint = decoded->plan.partitions[1].points[0].pointId;
        update(healthyPoint, false); QTRY_COMPARE(sender.status().pendingUpdates,1);
        auto delta = sender.next(2,&error); QVERIFY2(delta,qPrintable(error));
        auto data = decodePartitionDataFrame(delta->encoded); QVERIFY(data);
        QCOMPARE(data->kind,PartitionDataKind::Delta); QCOMPARE(data->identity.partitionId,healthy);
        QVERIFY(sender.completed(delta->ticket,true,2));
        auto ack = receipt(*data,delta->encoded);
        auto bad = ack; bad.identity.sessionEpoch = 8;
        QVERIFY(!sender.receive(bad,2,pointSource.latest()));
        QVERIFY(sender.receive(ack,2,pointSource.latest()));
        QCOMPARE(sender.status().pendingUpdates,0);
        sender.expire(1002);
        QCOMPARE(sender.status().resynchronizing,1); QCOMPARE(sender.status().inFlightFrames,0);
        auto request = sender.next(1003,&error); QVERIFY2(request,qPrintable(error));
        auto resync = decodePartitionDataFrame(request->encoded); QVERIFY(resync);
        QCOMPARE(resync->kind,PartitionDataKind::Resync); QCOMPARE(resync->identity.partitionId,blocked);
        QCOMPARE(resync->identity.incarnation,quint64(1)); QCOMPARE(resync->sequence,quint64(1));
        QVERIFY(sender.completed(request->ticket,true,1003));
        auto response = *resync; response.kind = PartitionDataKind::ResyncAck; response.identity.incarnation = 3;
        QVERIFY(!sender.receive(response,1003,pointSource.latest()));
        sender.expire(2004);
        auto retry = sender.next(2004,&error); QVERIFY2(retry,qPrintable(error));
        auto retried = decodePartitionDataFrame(retry->encoded); QVERIFY(retried);
        QCOMPARE(retried->kind,PartitionDataKind::Resync); QCOMPARE(retried->identity.incarnation,quint64(1));
        QVERIFY(sender.completed(retry->ticket,true,2004));
        response.identity.incarnation = 2;
        QVERIFY2(sender.receive(response,2004,pointSource.latest(),&error),qPrintable(error));
        QCOMPARE(sender.status().resynchronizing,0);
        auto restarted = sender.next(2005,&error); QVERIFY2(restarted,qPrintable(error));
        auto first = decodePartitionDataFrame(restarted->encoded); QVERIFY(first);
        QCOMPARE(first->kind,PartitionDataKind::SnapshotBegin); QCOMPARE(first->identity.incarnation,quint64(2));
        // A center-detected gap fences a frame that has not yet drained.
        PartitionDataFrame proactive; proactive.kind = PartitionDataKind::ResyncAck;
        proactive.identity = first->identity; proactive.identity.incarnation = 3; proactive.sequence = 1;
        QVERIFY(sender.receive(proactive,2005,pointSource.latest()));
        QCOMPARE(sender.status().resynchronizing,1);
        QVERIFY(sender.completed(restarted->ticket,true,2005));
        auto confirmation = sender.next(2006,&error); QVERIFY2(confirmation,qPrintable(error));
        auto requested = decodePartitionDataFrame(confirmation->encoded); QVERIFY(requested);
        QCOMPARE(requested->kind,PartitionDataKind::Resync); QCOMPARE(requested->identity.incarnation,quint64(2));
        QVERIFY(sender.completed(confirmation->ticket,true,2006));
        QVERIFY(sender.receive(proactive,2006,pointSource.latest()));
        QCOMPARE(sender.status().resynchronizing,0);
        // A replay of an already applied ACK cannot confirm a later batch.
        update(healthyPoint,true); QTRY_COMPARE(sender.status().pendingUpdates,1);
        std::optional<PartitionSenderOffer> later;
        std::optional<PartitionDataFrame> laterFrame;
        for(int i=0;i<10;++i) {
            auto offer=sender.next(2007,&error); QVERIFY2(offer,qPrintable(error));
            auto frame=decodePartitionDataFrame(offer->encoded); QVERIFY(frame);
            if(frame->identity.partitionId==healthy) { later=std::move(offer);laterFrame=std::move(frame);break; }
            QVERIFY(sender.completed(offer->ticket,true,2007));
        }
        QVERIFY(later); QVERIFY(laterFrame);
        QCOMPARE(laterFrame->kind,PartitionDataKind::Delta);
        QVERIFY(sender.completed(later->ticket,true,2007));
        QVERIFY(sender.receive(ack,2007,pointSource.latest()));
        QCOMPARE(sender.status().pendingUpdates,1);
        auto wrongReceipt=receipt(*laterFrame,later->encoded);wrongReceipt.receiptSha256=QByteArray(64,'a');
        QVERIFY(sender.receive(wrongReceipt,2007,pointSource.latest()));
        QCOMPARE(sender.status().resynchronizing,1);
        sender.clear();
        QVERIFY(sender.begin(decoded->plan,"instance",8,pointSource.bindings(),pointSource.lastStoreSequence(),
                             pointSource.latest(),{},limits));
        auto newSession = sender.next(2008,&error); QVERIFY2(newSession,qPrintable(error));
        QVERIFY(newSession->ticket != oldTicket);
        QVERIFY(!sender.completed(oldTicket,true,2008));
    }
    void extendedBundleRequiresCompactCapability()
    {
        QTemporaryDir directory;QVERIFY(directory.isValid());QString error;
        auto bundle=FrameworkAppRuntimeModelBuilder{}.buildRealtimeBundle(source(5000,1),u"revision",1,u"node",nullptr,&error,100000);
        QVERIFY2(bundle,qPrintable(error));QCOMPARE(bundle->manifest.schemaVersion,2);
        PrepareConfig request;request.context={"project","node","instance",1,"publication","revision",
            QCryptographicHash::hash(encodeRuntimeBundleManifest(bundle->manifest),QCryptographicHash::Sha256).toHex()};
        request.initiatedBy="tester";request.requiredCapabilities={"runtimeBundleV1","partitionedPointStreamV1"};
        PowerCommForwarder::Scada::ForwardWelcome welcome;welcome.nodeId="node";welcome.instanceId="instance";welcome.sessionEpoch=1;
        welcome.expectedConfigRevisions.insert("project",QString{});welcome.negotiatedCapabilities=request.requiredCapabilities;
        ManagedConfigService service(5000,directory.filePath("managed.json"));QByteArray result;auto factory=std::make_shared<BundleFactory>();
        QVERIFY(!service.stageBundleBlock(request.context,bundle->manifest,0,bundle->blocks[0],welcome));
        QVERIFY(service.prepareBundle(request,*bundle,welcome,&result,factory,request.requiredCapabilities));
        QCOMPARE(QJsonDocument::fromJson(result).object()["phase"].toString(),QString("rejected"));
        welcome.negotiatedCapabilities.insert("pointSnapshotCompactV2");
        QVERIFY(service.stageBundleBlock(request.context,bundle->manifest,0,bundle->blocks[0],welcome));
        QVERIFY(service.prepareBundle(request,*bundle,welcome,&result,factory,welcome.negotiatedCapabilities));
        QCOMPARE(QJsonDocument::fromJson(result).object()["phase"].toString(),QString("rejected"));
        request.requiredCapabilities.insert("pointSnapshotCompactV2");
        QVERIFY2(service.prepareBundle(request,*bundle,welcome,&result,factory,request.requiredCapabilities,&error),qPrintable(error));
        QCOMPARE(QJsonDocument::fromJson(result).object()["phase"].toString(),QString("prepared"));
    }
    void managedBundleActivationAndCommittedRestore()
    {
        QTemporaryDir directory;QVERIFY(directory.isValid());const auto path=directory.filePath("managed.json");
        QString error;auto bundle=build(source(4097,1),&error);QVERIFY2(bundle,qPrintable(error));
        PrepareConfig request;request.context={"project","node","instance",1,"publication","revision",
            QCryptographicHash::hash(encodeRuntimeBundleManifest(bundle->manifest),QCryptographicHash::Sha256).toHex()};
        request.initiatedBy="tester";request.requiredCapabilities={"runtimeBundleV1","partitionedPointStreamV1"};
        PowerCommForwarder::Scada::ForwardWelcome welcome;welcome.nodeId="node";welcome.instanceId="instance";welcome.sessionEpoch=1;
        welcome.expectedConfigRevisions.insert("project",QString{});welcome.negotiatedCapabilities=request.requiredCapabilities;
        auto factory=std::make_shared<BundleFactory>();
        {
            ManagedConfigService service(5000,path);QByteArray result;
            QVERIFY2(service.prepareBundle(request,*bundle,welcome,&result,factory,request.requiredCapabilities,&error),qPrintable(error));
            QCOMPARE(QJsonDocument::fromJson(result).object()["phase"].toString(),QString("prepared"));
            QVERIFY(!QFileInfo::exists(path));QVERIFY(service.actualRevision().isEmpty());
            auto staleWelcome=welcome;staleWelcome.sessionEpoch=2;
            QVERIFY(service.prepareBundle(request,*bundle,staleWelcome,&result,factory,request.requiredCapabilities));
            QCOMPARE(QJsonDocument::fromJson(result).object()["phase"].toString(),QString("rejected"));
            ForwardConfigContext context{"project","node","instance",1,"publication","revision",request.context.modelSha256};
            QByteArray activate;QVERIFY(ForwardConfigCodec::encodeActivate(context,&activate));QSignalSpy applied(&service,&ManagedConfigService::resultReady);
            QVERIFY(service.activate(activate,welcome,&error));
            service.revokeSession(); // accepted activation survives loss of its reply channel
            QTRY_VERIFY_WITH_TIMEOUT(!applied.isEmpty(),6000);
            QCOMPARE(service.actualRevision(),QString("revision"));QVERIFY(service.realtimeOnly());
            QCOMPARE(service.partitionPlan()->partitions.size(),2);QVERIFY(!service.recoveryCaptureValid());
            QVERIFY(QFileInfo::exists(path));QVERIFY(service.activate(activate,welcome));
        }
        {
            ManagedConfigService restored(5000,path);QSignalSpy running(&restored,&ManagedConfigService::restored);
            QVERIFY2(restored.restore(u"node",factory,&error),qPrintable(error));
            QVERIFY(restored.isApplying()); QVERIFY(restored.actualRevision().isEmpty());
            QTRY_COMPARE(running.size(),1);QVERIFY(running[0][0].toBool());
            QCOMPARE(restored.actualRevision(),QString("revision"));QVERIFY(restored.realtimeOnly());
            QCOMPARE(restored.pointSource()->bindings().size(),4097);QVERIFY(!restored.recoveryCaptureValid());
        }
        {
            const auto task=QString::fromLatin1(QCryptographicHash::hash("publication",QCryptographicHash::Sha256).toHex());
            QFile block(QDir(path+".bundles").filePath(task+"/block-0.json"));
            QVERIFY(block.open(QIODevice::WriteOnly|QIODevice::Truncate));QCOMPARE(block.write("corrupt"),qint64(7));block.close();
            ManagedConfigService damaged(5000,path);QSignalSpy running(&damaged,&ManagedConfigService::restored);
            QVERIFY(damaged.restore(u"node",factory));QVERIFY(damaged.isApplying());
            QTRY_COMPARE(running.size(),1);QVERIFY(!running[0][0].toBool());
            QVERIFY(damaged.actualRevision().isEmpty());QVERIFY(!damaged.isApplying());
            QByteArray result;QVERIFY(damaged.prepareBundle(request,*bundle,welcome,&result,factory,request.requiredCapabilities));
            QCOMPARE(QJsonDocument::fromJson(result).object()["phase"].toString(),QString("actualUnknown"));
        }
        QVERIFY(QFile::remove(path));ManagedConfigSnapshotStore pointers(path);QVERIFY(!pointers.confirmedAbsent());
        ManagedConfigService broken(5000,path);QVERIFY(!broken.restore(u"node",factory));
    }
    void bundleRepeatStageChecksEveryStoredByte()
    {
        QTemporaryDir directory;QVERIFY(directory.isValid());RuntimeBundleStore store(directory.path());
        const int count=qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_STAGE_POINTS")>0
            ?qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_STAGE_POINTS"):1000;
        QString error;auto bundle=build(source(count,1),&error);QVERIFY2(bundle,qPrintable(error));
        QVERIFY2(store.stage(u"repeat-task",*bundle,&error),qPrintable(error));
        QElapsedTimer timer;timer.start();std::optional<PowerComm::ForwardModel::DecodedRuntimeBundle> decoded;
        QVERIFY2(store.stage(u"repeat-task",*bundle,&error,&decoded),qPrintable(error));
        const auto elapsed=timer.elapsed();QVERIFY(decoded);QCOMPARE(decoded->model.points.size(),count);
        qInfo()<<"bundle repeat stage points"<<count<<"ms"<<elapsed;
        const auto task=QString::fromLatin1(QCryptographicHash::hash("repeat-task",QCryptographicHash::Sha256).toHex());
        QFile block(QDir(directory.path()).filePath(task+"/block-0.json"));QVERIFY(block.open(QIODevice::ReadWrite));
        auto bytes=block.readAll();QVERIFY(!bytes.isEmpty());bytes[0]=bytes[0]=='{'?'[':'{';QVERIFY(block.seek(0));QCOMPARE(block.write(bytes),qint64(bytes.size()));block.close();
        decoded.reset();error.clear();QVERIFY(!store.stage(u"repeat-task",*bundle,&error,&decoded));
        QCOMPARE(error,QString("RUNTIME_BUNDLE_STORE_BLOCK"));QVERIFY(!decoded);
    }
    void bundleStageCommitAndRestart()
    {
        QTemporaryDir directory; QVERIFY(directory.isValid());
        RuntimeBundleStore store(directory.path());
        QString error;
        auto bundle = build(source(501, 1), &error); QVERIFY(bundle);
        const auto digest = QCryptographicHash::hash(encodeRuntimeBundleManifest(bundle->manifest), QCryptographicHash::Sha256).toHex();
        QVERIFY(store.stageBlock(u"publication-1", bundle->manifest, 0, bundle->blocks[0]));
        QVERIFY(store.stageBlock(u"publication-1", bundle->manifest, 0, bundle->blocks[0]));
        QVERIFY(!store.stageBlock(u"publication-1", bundle->manifest, 0, bundle->blocks[0] + 'x'));
        QVERIFY(!store.committed());
        QVERIFY2(store.stage(u"publication-1", *bundle, &error), qPrintable(error));
        QVERIFY(!store.committed()); // prepared data must not become restart configuration
        QVERIFY(store.staged(u"publication-1"));
        QVERIFY(store.stage(u"publication-1", *bundle));
        QVERIFY(!store.commit(u"publication-1", digest, 1));
        QVERIFY(!store.commit(u"publication-1", QByteArray(64, 'a'), 0));
        QVERIFY(store.commit(u"publication-1", digest, 0));
        QVERIFY(store.commit(u"publication-1", digest, 0)); // lost reply, reconcile original task
        const auto restored = RuntimeBundleStore(directory.path()).committed(); QVERIFY(restored);
        QCOMPARE(restored->receipt.publicationId, "publication-1");
        QCOMPARE(restored->receipt.generation, quint64(1));
        QCOMPARE(restored->bundle.blocks, bundle->blocks);
        auto changedSource = source(502, 1);
        auto changed = build(changedSource, &error); QVERIFY(changed);
        QVERIFY(!store.stage(u"publication-1", *changed)); // immutable publication identity
        QVERIFY(store.stage(u"publication-2", *changed));
        QCOMPARE(store.committed()->receipt.publicationId, "publication-1");
        const auto nextDigest = QCryptographicHash::hash(encodeRuntimeBundleManifest(changed->manifest), QCryptographicHash::Sha256).toHex();
        QVERIFY(!store.commit(u"publication-2", nextDigest, 0));
        QVERIFY(store.commit(u"publication-2", nextDigest, 1));
        const auto path = QDir(directory.path()).filePath(QString::fromLatin1(
            QCryptographicHash::hash("publication-2", QCryptographicHash::Sha256).toHex()) + "/block-0.json");
        QFile corrupt(path); QVERIFY(corrupt.open(QIODevice::WriteOnly)); corrupt.write("corrupt"); corrupt.close();
        QVERIFY(!store.committed()); // never silently fall back to the old revision
        QVERIFY(!store.stage(u"publication-2", *changed));
    }
    void damagedStagedBundleFailsActivationClosed()
    {
        QTemporaryDir directory; QVERIFY(directory.isValid()); const auto path=directory.filePath("managed.json");
        QString error; const auto bundle=build(source(1,1),&error); QVERIFY2(bundle,qPrintable(error));
        PrepareConfig request; request.context={"project","node","instance",1,"publication","revision",
            QCryptographicHash::hash(encodeRuntimeBundleManifest(bundle->manifest),QCryptographicHash::Sha256).toHex()};
        request.initiatedBy="tester";request.requiredCapabilities={"runtimeBundleV1","partitionedPointStreamV1"};
        PowerCommForwarder::Scada::ForwardWelcome welcome;welcome.nodeId="node";welcome.instanceId="instance";welcome.sessionEpoch=1;
        welcome.expectedConfigRevisions.insert("project",QString{});welcome.negotiatedCapabilities=request.requiredCapabilities;
        ManagedConfigService service(5000,path);QByteArray result;auto factory=std::make_shared<BundleFactory>();
        QVERIFY(service.prepareBundle(request,*bundle,welcome,&result,factory,request.requiredCapabilities));
        const auto task=QString::fromLatin1(QCryptographicHash::hash("publication",QCryptographicHash::Sha256).toHex());
        QFile block(QDir(path+".bundles").filePath(task+"/block-0.json"));
        QVERIFY(block.open(QIODevice::WriteOnly|QIODevice::Truncate));QCOMPARE(block.write("corrupt"),qint64(7));block.close();
        ForwardConfigContext context{"project","node","instance",1,"publication","revision",request.context.modelSha256};
        QByteArray activate;QVERIFY(ForwardConfigCodec::encodeActivate(context,&activate));QSignalSpy replies(&service,&ManagedConfigService::resultReady);
        QVERIFY(service.activate(activate,welcome));QTRY_VERIFY_WITH_TIMEOUT(!replies.isEmpty(),6000);
        QCOMPARE(QJsonDocument::fromJson(replies.last()[0].toByteArray()).object()["phase"].toString(),QString("actualUnknown"));
        QVERIFY(service.actualRevision().isEmpty());QVERIFY(!QFileInfo::exists(path));
        QVERIFY(service.prepareBundle(request,*bundle,welcome,&result,factory,request.requiredCapabilities));
        QCOMPARE(QJsonDocument::fromJson(result).object()["phase"].toString(),QString("actualUnknown"));
    }
    void bundleStagingHasGlobalDiskAndTaskBudget()
    {
        QTemporaryDir directory; QVERIFY(directory.isValid());
        RuntimeBundleStore store(directory.path());
        QString error;
        const auto bundle = build(source(1, 1), &error); QVERIFY2(bundle, qPrintable(error));
        for (int i = 0; i < RuntimeBundleStoreBudget::MaximumTasks; ++i)
            QVERIFY(store.stageBlock(QString("task-%1").arg(i), bundle->manifest, 0, bundle->blocks[0]));
        QVERIFY(!store.stageBlock(u"task-overflow", bundle->manifest, 0, bundle->blocks[0], &error));
        QCOMPARE(error, QString("RUNTIME_BUNDLE_STORE_BUDGET"));
        QVERIFY(store.stageBlock(u"task-0", bundle->manifest, 0, bundle->blocks[0]));

        QTemporaryDir diskDirectory; QVERIFY(diskDirectory.isValid());
        QFile full(diskDirectory.filePath("occupied"));
        QVERIFY(full.open(QIODevice::WriteOnly));
        QVERIFY(full.resize(RuntimeBundleStoreBudget::MaximumDiskBytes));
        full.close();
        RuntimeBundleStore fullStore(diskDirectory.path());
        QVERIFY(!fullStore.stageBlock(u"task", bundle->manifest, 0, bundle->blocks[0], &error));
        QCOMPARE(error, QString("RUNTIME_BUNDLE_STORE_BUDGET"));
    }
    void extendedPartitionRetainsChangesDuringSnapshot()
    {
        QString error;auto bundle=FrameworkAppRuntimeModelBuilder{}.buildRealtimeBundle(source(1,1),u"revision",1,u"node",nullptr,&error,100000);
        QVERIFY2(bundle,qPrintable(error));auto decoded=PowerComm::ForwardModel::decodeRuntimeBundleModel(*bundle,&error);QVERIFY(decoded);
        PowerComm::App::ProjectRuntime runtime;QVERIFY(runtime.load(decoded->model,{}));ManagedPointSource pointSource;QVERIFY(pointSource.attach(&runtime,&decoded->plan));
        PartitionedJournalBudget budget;budget.partitionUpdates=5000;budget.nodeUpdates=5000;
        budget.partitionBytes=8*1024*1024;budget.nodeBytes=8*1024*1024;QVERIFY(budget.valid());
        PartitionedPointJournal journal;QVERIFY(journal.begin(decoded->plan,"instance",pointSource.bindings(),0,{},budget,&error,true));
        connect(&pointSource,&ManagedPointSource::projectedObserved,&pointSource,[&](const auto &event){QVERIFY2(journal.observe(event,&error),qPrintable(error));});
        const auto binding=pointSource.bindings().cbegin().value();
        auto update=[&](bool value){PowerComm::App::PointValue current;current.pointId=binding.pointId;current.value=value;
            current.quality.validity=PowerComm::App::Validity::Good;current.quality.protocolRawCode=QByteArray(1,char(0));
            current.receiveTimestamp.absoluteUtc=QDateTime::currentDateTimeUtc();PowerComm::App::PropagationContext origin;
            origin.originBindingId=binding.id;origin.originChannelId=binding.channelId;origin.originGeneration=1;
            return bool(runtime.pointStore()->update(current,origin));};
        QVERIFY(update(false));QTRY_COMPARE(pointSource.lastStoreSequence(),quint64(1));
        const auto snapshot=journal.nextSnapshot(1024*1024,&error);QVERIFY2(snapshot,qPrintable(error));
        for(int i=0;i<5000;++i){QVERIFY(update(i%2==0));if(i%100==99)QTRY_COMPARE(journal.pendingUpdates(),qsizetype(i+1));}
        QCOMPARE(journal.pendingUpdates(),qsizetype(5000));QVERIFY(journal.resyncPartitions().isEmpty());
        QVERIFY(journal.acknowledgeSnapshot(snapshot->partitionId,snapshot->incarnation,snapshot->receiptDigest));
        int delivered=0;while(journal.pendingUpdates()) {const auto batch=journal.nextBatch(1024*1024,&error);QVERIFY2(batch,qPrintable(error));
            delivered+=QJsonDocument::fromJson(batch->payload).object()["updates"].toArray().size();
            QVERIFY(journal.acknowledgeBatch(batch->partitionId,batch->incarnation,batch->receiptDigest));}
        QCOMPARE(delivered,5000);QVERIFY(journal.resyncPartitions().isEmpty());
    }
    void routingReceiptsAndPartitionOverflow()
    {
        QString error;
        const auto bundle = build(source(4, 2), &error); QVERIFY2(bundle, qPrintable(error));
        const auto decoded = PowerComm::ForwardModel::decodeRuntimeBundleModel(*bundle, &error); QVERIFY(decoded);
        PowerComm::App::ProjectRuntime runtime; QVERIFY(runtime.load(decoded->model, {}));
        ManagedPointSource source; QVERIFY(source.attach(&runtime, &decoded->plan)); QVERIFY(source.canStream());
        PartitionedPointJournal journal;
        PartitionedJournalBudget budget; budget.partitionUpdates = 2; budget.inFlightTransfers = 2;
        QVERIFY(journal.begin(decoded->plan, "instance", source.bindings(), 0, {}, budget));
        QObject::connect(&source, &ManagedPointSource::projectedObserved, &source,
                         [&](const auto &event) { QVERIFY2(journal.observe(event, &error), qPrintable(error)); });
        auto send = [&](const QString &id, bool value) {
            const auto binding = source.bindings().value(id);
            PowerComm::App::PointValue current;
            current.pointId = binding.pointId; current.value = value;
            current.quality.validity = PowerComm::App::Validity::Good;
            current.quality.protocolRawCode = QByteArray(1, char(0));
            current.receiveTimestamp.absoluteUtc = QDateTime::currentDateTimeUtc();
            PowerComm::App::PropagationContext origin;
            origin.originBindingId = binding.id; origin.originChannelId = binding.channelId; origin.originGeneration = 1;
            QVERIFY(runtime.pointStore()->update(current, origin));
        };
        for (const auto &p : decoded->model.points) send(p.id.value, false);
        QTRY_COMPARE(source.latest().size(), 4);
        auto first = journal.nextSnapshot(1024 * 1024, &error); QVERIFY2(first, qPrintable(error));
        auto second = journal.nextSnapshot(1024 * 1024); QVERIFY(second);
        QVERIFY(journal.inFlightBytes() > 0);
        QVERIFY(!journal.nextSnapshot(1024 * 1024));
        QVERIFY(first->partitionId != second->partitionId);
        QVERIFY(!journal.acknowledgeSnapshot(first->partitionId, first->incarnation, "wrong"));
        QVERIFY(journal.acknowledgeSnapshot(first->partitionId, first->incarnation, first->receiptDigest));
        QVERIFY(journal.acknowledgeSnapshot(second->partitionId, second->incarnation, second->receiptDigest));
        QCOMPARE(journal.inFlightBytes(), 0);
        const auto a = decoded->plan.partitions[0].points[0].pointId;
        const auto b = decoded->plan.partitions[1].points[0].pointId;
        send(a, true); send(b, true); QTRY_COMPARE(journal.pendingUpdates(), 2);
        auto ba = journal.nextBatch(1024 * 1024); auto bb = journal.nextBatch(1024 * 1024);
        QVERIFY(ba); QVERIFY(bb); QVERIFY(ba->partitionId != bb->partitionId);
        // Global store gaps from the other partition never enter wire sequences.
        for (const auto *batch : {&*ba, &*bb})
            QCOMPARE(QJsonDocument::fromJson(batch->payload).object()["updates"].toArray()[0].toObject()["sequence"].toString(), "1");
        QVERIFY(journal.acknowledgeBatch(bb->partitionId, bb->incarnation, bb->receiptDigest));
        send(b, false); QTRY_COMPARE(journal.pendingUpdates(), 2);
        const auto next = journal.nextBatch(1024 * 1024); QVERIFY(next);
        // A late acknowledgement cannot confirm the next batch on the same stream.
        QVERIFY(!journal.acknowledgeBatch(bb->partitionId, bb->incarnation, bb->receiptDigest));
        QCOMPARE(journal.pendingUpdates(), 2);
        QVERIFY(journal.acknowledgeBatch(next->partitionId, next->incarnation, next->receiptDigest));
        // Leave A unacknowledged, exhaust only A; B keeps making progress.
        send(a, false); send(a, true); QTRY_COMPARE(journal.resyncPartitions().size(), 1);
        QCOMPARE(journal.resyncPartitions().first(), first->partitionId);
        QVERIFY(!journal.acknowledgeBatch(ba->partitionId, ba->incarnation, ba->receiptDigest));
        send(b, true); QTRY_COMPARE(journal.pendingUpdates(), 1);
        const auto healthy = journal.nextBatch(1024 * 1024); QVERIFY(healthy);
        QVERIFY(journal.acknowledgeBatch(healthy->partitionId, healthy->incarnation, healthy->receiptDigest));
        QCOMPARE(journal.pendingBytes(), 0);
        QCOMPARE(journal.inFlightBytes(), 0);
        QVERIFY(journal.restartPartition(first->partitionId, first->incarnation, source.latest()));
        auto restarted = journal.nextSnapshot(1024 * 1024); QVERIFY(restarted);
        QCOMPARE(restarted->incarnation, quint64(2));
        QVERIFY(!journal.acknowledgeSnapshot(first->partitionId, first->incarnation, first->receiptDigest));
        QVERIFY(journal.acknowledgeSnapshot(restarted->partitionId, restarted->incarnation, restarted->receiptDigest));
        QVERIFY(journal.resyncPartitions().isEmpty());
    }
};
QTEST_GUILESS_MAIN(PartitionedJournalTest)
#include "partitioned_journal_tests.moc"
