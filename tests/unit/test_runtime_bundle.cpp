#include "powercommscada/integration/forward/RuntimeModelBuilder.h"
#include <powercomm/forwardmodel/RuntimeBundleModel.h>
#include <powercomm/forwardwire/RuntimeBundleTransfer.h>
#include <powercomm/forwardwire/PartitionDataFrame.h>
#include <powercomm/app/runtime/projectruntime.h>
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTest>
#include <QElapsedTimer>

using namespace PowerComm::ForwardWire;
using namespace powercommscada::integration::forward_;
namespace {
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
    return FrameworkAppRuntimeModelBuilder{}.buildRealtimeBundle(value, u"revision", 1, u"node", nullptr, error);
}
}
class RuntimeBundleTest : public QObject {
    Q_OBJECT
private slots:
    void expandedV2ForwardingKeepsExistingBundleFormat()
    {
        auto values=source(2,1);
        QJsonObject destination{{"destinationId","upstream"},{"name","Output"},{"nodeId","node"},
            {"enabled",true},{"protocol","iec104Server"},{"qualityLossPolicy","allowWithDiagnostic"},
            {"sendPolicy",QJsonObject{{"mode","onChange"},{"deadband",0},{"intervalMs",1000},{"durable",false}}},
            {"iec104Server",QJsonObject{{"listenAddress","127.0.0.1"},{"port",12404},{"commonAddress",1},
                {"maximumConnections",4},{"independentSessions",true},{"interrogationEnabled",true},
                {"clockSynchronizationEnabled",false},{"stationTimeZone","UTC"}}}};
        QJsonObject configuration{{"schemaVersion",1},{"projectId","project"},
            {"destinations",QJsonArray{destination}},{"mappings",QJsonArray{}}};
        for(int i=0;i<2;++i)values.points[i].rangeOutputs.append({QString("range-%1").arg(i),"upstream",quint32(i+1),1,true});
        values.forwardingConfigurationJson=QJsonDocument(configuration).toJson(QJsonDocument::Compact);
        QString error;const auto legacy=build(values,&error);QVERIFY2(legacy,qPrintable(error));
        configuration["schemaVersion"]=2;configuration["iec104Ranges"]=QJsonArray{};
        values.forwardingConfigurationJson=QJsonDocument(configuration).toJson(QJsonDocument::Compact);
        const auto current=build(values,&error);QVERIFY2(current,qPrintable(error));
        QCOMPARE(current->blocks,legacy->blocks); // Same committed schema-6 payloads and identities.
        configuration["iec104Ranges"]=QJsonArray{QJsonObject{{"rangeId","not-expanded"}}};
        values.forwardingConfigurationJson=QJsonDocument(configuration).toJson(QJsonDocument::Compact);
        QVERIFY(!build(values,&error));QCOMPARE(error,QString("RUNTIME_BUNDLE_FORWARDING_INVALID"));
    }
    void optInExtendedPartitionBundle()
    {
        QString error;
        const int count=qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_EXTENDED_POINTS")==100000?100000:10000;
        const auto bundle=FrameworkAppRuntimeModelBuilder{}.buildRealtimeBundle(source(count,1),u"revision",1,u"node",nullptr,&error,100000);
        QVERIFY2(bundle,qPrintable(error));QCOMPARE(bundle->manifest.schemaVersion,2);
        QCOMPARE(bundle->manifest.partitions.size(),1);QCOMPARE(bundle->manifest.partitions.first().pointCount,count);
        QCOMPARE(bundle->blocks.size(),count/500);const auto manifest=encodeRuntimeBundleManifest(bundle->manifest);
        const auto decodedManifest=decodeRuntimeBundleManifest(manifest);QVERIFY(decodedManifest);QCOMPARE(decodedManifest->schemaVersion,2);
        const auto plan=FrameworkAppRuntimeModelBuilder{}.validatedBundlePlan(*bundle,&error);
        QVERIFY2(plan,qPrintable(error));QCOMPARE(plan->schemaVersion,2);QCOMPARE(plan->partitions.first().points.size(),count);
        auto legacy=bundle->manifest;legacy.schemaVersion=1;QVERIFY(!validateRuntimeBundleManifest(legacy));
    }
    void fullCapacityTypedLoadWithoutOversizedJson()
    {
        QString error;
        const auto bundle = build(source(100000, 80), &error);
        QVERIFY2(bundle, qPrintable(error));
        QCOMPARE(bundle->manifest.partitions.size(), 80);
        QCOMPARE(bundle->blocks.size(), 240);
        const auto manifest = encodeRuntimeBundleManifest(bundle->manifest);
        QVERIFY(manifest.size() < RuntimeBundleLimits::ManifestBytes);
        QVERIFY(decodeRuntimeBundleManifest(manifest));
        const auto decoded = PowerComm::ForwardModel::decodeRuntimeBundleModel(*bundle, &error);
        QVERIFY2(decoded, qPrintable(error));
        QCOMPARE(decoded->model.channels.size(), 80);
        QCOMPARE(decoded->model.points.size(), 100000);
        QCOMPARE(decoded->model.bindings.size(), 100000);
        const auto projected = FrameworkAppRuntimeModelBuilder{}.validatedBundleInputs(*bundle, &error);
        QVERIFY2(projected, qPrintable(error));
        QCOMPARE(projected->bindings.size(), 100000);
        QCOMPARE(runtimePartitionPlanDigest(projected->plan),bundle->manifest.planSha256);
        QCOMPARE(projected->bindings.value("p-000000").bindingId,QString("b-0"));
        QCOMPARE(projected->bindings.value("p-000000").valueKind,QString("singlePoint"));
        // Load only: no connection is started by this test.
        PowerComm::App::ProjectRuntime runtime;
        QVERIFY(runtime.load(decoded->model, {}));
        QCOMPARE(runtime.project().channels.size(), 80);
    }
    void unifiedOutputAcrossBlocksAndInputOnlyProjection()
    {
        QElapsedTimer timing;timing.start();
        auto values=source(100000,80);
        QJsonObject destination{{"destinationId","upstream"},{"name","Output"},{"nodeId","node"},
            {"enabled",true},{"protocol","iec104Server"},{"qualityLossPolicy","allowWithDiagnostic"},
            {"sendPolicy",QJsonObject{{"mode","onChange"},{"deadband",0},{"intervalMs",1000},{"durable",false}}},
            {"iec104Server",QJsonObject{{"listenAddress","127.0.0.1"},{"port",12404},{"commonAddress",1},
                {"maximumConnections",4},{"independentSessions",false},{"interrogationEnabled",true},
                {"clockSynchronizationEnabled",false},{"stationTimeZone","UTC"}}}};
        values.forwardingConfigurationJson=QJsonDocument(QJsonObject{{"schemaVersion",1},{"projectId","project"},
            {"destinations",QJsonArray{destination}},{"mappings",QJsonArray{}}}).toJson(QJsonDocument::Compact);
        for(int i=0;i<values.points.size();++i)
            values.points[i].rangeOutputs.append({QString("range-%1").arg(i),"upstream",quint32(i+1),1,true});
        QString error;const auto bundle=build(values,&error);QVERIFY2(bundle,qPrintable(error));
        qInfo()<<"output bundle build ms"<<timing.restart();
        const auto decoded=PowerComm::ForwardModel::decodeRuntimeBundleModel(*bundle,&error);
        QVERIFY2(decoded,qPrintable(error));QCOMPARE(decoded->model.channels.size(),81);
        QCOMPARE(decoded->model.points.size(),200000);QCOMPARE(decoded->model.mappings.size(),100000);
        qInfo()<<"output bundle decode ms"<<timing.restart();
        QCOMPARE(decoded->model.forwardRules.size(),80);
        QCOMPARE(decoded->model.forwardRules.first().filter.pointIds.size(),1250);
        const auto projected=FrameworkAppRuntimeModelBuilder{}.validatedBundleInputs(*bundle,&error);
        QVERIFY2(projected,qPrintable(error));QCOMPARE(projected->bindings.size(),100000);
        qInfo()<<"output bundle projection ms"<<timing.restart();
        PowerComm::App::ProjectRuntime runtime;QVERIFY(runtime.load(decoded->model,{}));
        qInfo()<<"output runtime load ms"<<timing.restart();
        values.points.last().rangeOutputs[0].ioa=1;
        QVERIFY(!build(values,&error));QCOMPARE(error,QString("RUNTIME_BUNDLE_OUTPUT_DUPLICATE"));
    }
    void boundedStagingAndCorruption()
    {
        QString error;
        const auto bundle = build(source(501, 1), &error); QVERIFY2(bundle, qPrintable(error));
        RuntimeBundleStaging staging;
        QVERIFY(staging.begin(bundle->manifest));
        QVERIFY(!staging.begin(bundle->manifest));
        QVERIFY(!staging.take());
        QVERIFY(!staging.accept(-1, bundle->blocks[0]));
        QVERIFY(!staging.accept(0, bundle->blocks[0] + ' '));
        QVERIFY(staging.accept(1, bundle->blocks[1]));
        QVERIFY(staging.accept(1, bundle->blocks[1]));
        QCOMPARE(staging.receivedBlocks(), 1);
        QVERIFY(!staging.complete());
        QVERIFY(staging.accept(0, bundle->blocks[0]));
        QVERIFY(staging.complete());
        const auto received = staging.take(); QVERIFY(received); QVERIFY(validateRuntimeBundle(*received));
        QCOMPARE(staging.receivedBytes(), 0);
        auto bad = *bundle; bad.blocks[0][10] = '!'; QVERIFY(!validateRuntimeBundle(bad));
        QVERIFY(!FrameworkAppRuntimeModelBuilder{}.validatedBundleInputs(bad));
        bad = *bundle; bad.manifest.planSha256.fill('a');
        QVERIFY(!PowerComm::ForwardModel::decodeRuntimeBundleModel(bad));
    }
    void transferFramesBindIdentityAndFitBudget()
    {
        QString error;
        const auto bundle = FrameworkAppRuntimeModelBuilder{}.buildRealtimeBundle(
            source(501, 1), u"revision", 1, u"node", nullptr, &error,
            RuntimePartitionLimits::PointsPerPartition); QVERIFY2(bundle, qPrintable(error));
        RuntimeBundleMessage begin;
        begin.identity = {"project", "node", "instance", "publication", "revision", 5,
            QCryptographicHash::hash(encodeRuntimeBundleManifest(bundle->manifest), QCryptographicHash::Sha256).toHex()};
        begin.manifest = bundle->manifest;
        begin.initiatedBy = "operator";
        begin.requiredCapabilities = {"runtimeBundleV1", "partitionedPointStreamV1"};
        auto bytes = encodeRuntimeBundleMessage(begin);
        QVERIFY(!bytes.isEmpty()); QVERIFY(bytes.size() + 4 <= RuntimePartitionLimits::FrameBytes);
        const auto decoded = decodeRuntimeBundleMessage(bytes); QVERIFY(decoded);
        QVERIFY(decoded->identity == begin.identity);
        auto extended = begin;extended.manifest.schemaVersion = 2;
        extended.identity.manifestSha256 = QCryptographicHash::hash(encodeRuntimeBundleManifest(extended.manifest),QCryptographicHash::Sha256).toHex();
        QVERIFY(encodeRuntimeBundleMessage(extended).isEmpty());
        extended.requiredCapabilities.insert("pointSnapshotCompactV2");
        const auto extendedBytes=encodeRuntimeBundleMessage(extended);QVERIFY(!extendedBytes.isEmpty());
        QVERIFY(decodeRuntimeBundleMessage(extendedBytes));
        auto tampered = begin; tampered.identity.manifestSha256.fill('a');
        QVERIFY(encodeRuntimeBundleMessage(tampered).isEmpty());
        bytes.append(' '); QVERIFY(!decodeRuntimeBundleMessage(bytes));
        RuntimeBundleMessage block;
        block.kind = RuntimeBundleMessageKind::Block; block.identity = begin.identity;
        block.blockIndex = 0; block.block = bundle->blocks[0];
        bytes = encodeRuntimeBundleMessage(block);
        QVERIFY(!bytes.isEmpty()); QVERIFY(bytes.size() + 4 <= RuntimePartitionLimits::FrameBytes);
        QCOMPARE(runtimeBundleBlockFrameBytes(block.identity,block.blockIndex,block.block.size()),bytes.size()+4);
        for(const auto size : {qsizetype(1),qsizetype(2),qsizetype(3),qsizetype(4),qsizetype(700*1024)}) {
            block.blockIndex=127;block.block=QByteArray(size,'x');
            const auto encoded=encodeRuntimeBundleMessage(block);QVERIFY(!encoded.isEmpty());
            QCOMPARE(runtimeBundleBlockFrameBytes(block.identity,block.blockIndex,size),encoded.size()+4);
        }
        block.block=QByteArray(128,char(0xff));
        QCOMPARE(runtimeBundleBlockFrameBytes(block.identity,block.blockIndex,block.block.size()),
                 encodeRuntimeBundleMessage(block).size()+4);
        QVERIFY(runtimeBundleBlockFrameBytes(block.identity,-1,1)<0);
        QVERIFY(runtimeBundleBlockFrameBytes(block.identity,0,0)<0);
        block.blockIndex=0;block.block=bundle->blocks[0];
        const auto received = decodeRuntimeBundleMessage(bytes); QVERIFY(received);
        QCOMPARE(received->block, block.block);
        block.block = QByteArray(RuntimeBundleLimits::BlockBytes + 1, 'x');
        QVERIFY(encodeRuntimeBundleMessage(block).isEmpty());
    }
    void partitionFramesAreBoundedAndCanonical()
    {
        PartitionDataFrame frame;
        frame.identity={"project","revision","node","instance","partition",QByteArray(64,'a'),3,9};
        frame.kind=PartitionDataKind::SnapshotChunk;frame.sequence=1;
        frame.payload=QByteArray(PartitionDataFrameLimits::PayloadBytes,'x');
        auto bytes=encodePartitionDataFrame(frame);QVERIFY(!bytes.isEmpty());
        QVERIFY(bytes.size()+4<=PartitionDataFrameLimits::CompleteFrameBytes);
        QCOMPARE(peekPartitionDataFramePartition(bytes),std::optional<QString>("partition"));
        auto wrongRoute=bytes;wrongRoute[5]='X';
        QVERIFY(peekPartitionDataFramePartition(wrongRoute));QVERIFY(!decodePartitionDataFrame(wrongRoute));
        auto wrongMagic=bytes;wrongMagic[0]='X';QVERIFY(!peekPartitionDataFramePartition(wrongMagic));
        auto decoded=decodePartitionDataFrame(bytes);QVERIFY(decoded);QVERIFY(decoded->identity==frame.identity);
        QCOMPARE(decoded->payload,frame.payload);
        frame.payload.append('x');QVERIFY(encodePartitionDataFrame(frame).isEmpty());
        frame.payload.clear();frame.kind=PartitionDataKind::DeltaAck;frame.sequence=12;
        frame.receiptSha256=QByteArray(64,'b');bytes=encodePartitionDataFrame(frame);
        decoded=decodePartitionDataFrame(bytes);QVERIFY(decoded);QCOMPARE(decoded->receiptSha256,frame.receiptSha256);
        QVERIFY(!decodePartitionDataFrame(bytes+' '));
        frame.identity.sessionEpoch=0;QVERIFY(encodePartitionDataFrame(frame).isEmpty());
        frame.identity.sessionEpoch=3;frame.receiptSha256.clear();QVERIFY(encodePartitionDataFrame(frame).isEmpty());
        frame.kind=PartitionDataKind::Resync;QVERIFY(encodePartitionDataFrame(frame).isEmpty());
        frame.sequence=1;QVERIFY(decodePartitionDataFrame(encodePartitionDataFrame(frame)));
        frame.kind=PartitionDataKind::ResyncAck;QVERIFY(decodePartitionDataFrame(encodePartitionDataFrame(frame)));
        frame.sequence=12;
        frame.kind=PartitionDataKind::SyncBarrier;frame.streamId="stream";frame.snapshotId="snapshot";
        const auto barrier=encodePartitionDataFrame(frame);QVERIFY(!barrier.isEmpty());
        const auto sync=decodePartitionDataFrame(barrier);QVERIFY(sync);QCOMPARE(sync->sequence,quint64(12));
        frame.kind=PartitionDataKind::SyncBarrierAck;
        frame.receiptSha256=QCryptographicHash::hash(barrier,QCryptographicHash::Sha256).toHex();
        QVERIFY(decodePartitionDataFrame(encodePartitionDataFrame(frame)));
        frame.snapshotId.clear();QVERIFY(encodePartitionDataFrame(frame).isEmpty());
    }
    void globalSourceAndModeValidation()
    {
        QString error;
        auto values = source(501, 1);
        values.points.last().inputs[0].ioa = values.points.first().inputs[0].ioa;
        QVERIFY(!build(values, &error));
        values = source(2, 2); values.channels[1].port = values.channels[0].port;
        QVERIFY(!build(values, &error));
        values.channels[1].remoteAddress = "::ffff:127.0.0.1";
        QVERIFY(!build(values, &error));
        values = source(1, 1); values.forwardingConfigurationJson = "{}";
        QVERIFY(!build(values, &error));
        values = source(1, 1); values.points[0].inputs[0].enabled = false;
        QVERIFY(!build(values, &error));
    }
};
QTEST_GUILESS_MAIN(RuntimeBundleTest)
#include "test_runtime_bundle.moc"
