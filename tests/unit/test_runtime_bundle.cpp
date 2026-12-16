#include "powercommscada/integration/forward/RuntimeModelBuilder.h"
#include <powercomm/forwardmodel/RuntimeBundleModel.h>
#include <powercomm/forwardwire/RuntimeBundleTransfer.h>
#include <powercomm/forwardwire/PartitionDataFrame.h>
#include <powercomm/app/runtime/projectruntime.h>
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTest>
#include <powercomm/controlwire/ForwardControlCapacity.h>
#include <QElapsedTimer>
#include <QFile>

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
        p.pointId = QString("p-%1").arg(i, qEnvironmentVariableIsSet("POWERCOMMSCADA_TEST_LONG_IDS") ? 62 : 6, 10, QChar('0')); p.name = qEnvironmentVariableIsSet("POWERCOMMSCADA_TEST_MAX_NAMES") ? QString(200,QChar(0x6d4b)) : p.pointId;
        p.type = RuntimePointType::SinglePoint;
        p.inputs.append({QString("b-%1").arg(i, qEnvironmentVariableIsSet("POWERCOMMSCADA_TEST_LONG_IDS") ? 62 : 1, 10, QChar('0')), result.channels[i % channels].channelId,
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
    void iec104ControlInventoryIsBoundedCanonicalAndSeparate()
    {
        auto bundle=build(source(3,1),nullptr);QVERIFY(bundle);
        auto &manifest=bundle->manifest;
        const auto legacy=encodeRuntimeBundleManifest(manifest);
        QVERIFY(!legacy.contains("iec104ControlInventory"));
        QJsonObject row{{"destinationId","dispatch"},{"targetId","breaker-close"},{"action","close"},
            {"upstreamCa",1},{"upstreamIoa",951},{"channelId","c-0"},{"downstreamCa",1},
            {"downstreamIoa",71},{"downstreamMode","direct"}};
        manifest.iec104ControlInventory={{"schemaVersion",1},{"rows",QJsonArray{row}}};
        const auto encoded=encodeRuntimeBundleManifest(manifest);
        QVERIFY(!encoded.isEmpty()&&encoded!=legacy);
        const auto decoded=decodeRuntimeBundleManifest(encoded);
        QVERIFY(decoded);QCOMPARE(decoded->iec104ControlInventory,manifest.iec104ControlInventory);
        QVERIFY(validateRuntimeBundle(*bundle));
        const auto digest=runtimeBundleIec104ControlInventorySha256(manifest);
        QCOMPARE(digest.size(),qsizetype(64));
        auto variant=row;variant["downstreamMode"]="selectBeforeExecute";
        manifest.iec104ControlInventory["rows"]=QJsonArray{variant};
        QVERIFY(runtimeBundleIec104ControlInventorySha256(manifest)!=digest);
        const auto rejects=[&](const QJsonArray &bad){
            manifest.iec104ControlInventory["rows"]=bad;
            return encodeRuntimeBundleManifest(manifest).isEmpty();
        };
        variant=row;variant["execute"]=true;QVERIFY(rejects({variant}));
        variant=row;variant["channelId"]="other-node-channel";QVERIFY(rejects({variant}));
        variant=row;variant["upstreamCa"]=0;QVERIFY(rejects({variant}));
        variant=row;variant["targetId"]="breaker-duplicate";QVERIFY(rejects({row,variant}));
        variant=row;variant["upstreamIoa"]=952;QVERIFY(rejects({variant,row}));
        variant=row;variant["action"]="open";variant["downstreamIoa"]=72;QVERIFY(rejects({row,variant}));
        QJsonArray huge;
        for(int i=0;i<PowerComm::ControlWire::MaximumForwardControlRoutes;++i){
            variant=row;
            variant["upstreamIoa"]=i+1;
            variant["targetId"]=QString("t-%1").arg(i,62,10,QChar('0'));
            huge.append(variant);
        }
        manifest.iec104ControlInventory["rows"]=huge;
        const auto large=encodeRuntimeBundleManifest(manifest);
        QVERIFY(large.size()>1024*1024);
        const auto read=decodeRuntimeBundleManifest(large);
        QVERIFY(read);QCOMPARE(read->iec104ControlInventory["rows"].toArray().size(),huge.size());
        variant["upstreamIoa"]=huge.size()+1;
        huge.append(variant);
        QVERIFY(rejects(huge));
    }
    void mixedMmsAnd104RetainResourcesAndSourceProtocol() {
        auto input=source(3,1);
        QFile file(QFINDTESTDATA("../forward/data/iec61850_minimal.scd"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        auto channel=input.channels.first();
        channel.protocolId="iec61850";channel.channelId="mms";channel.port=102;
        channel.ied="IED1";channel.accessPoint="S1";channel.sclXml=file.readAll();
        channel.reports={QJsonObject{{"domain","FUNCTIONAL_LD"},{"reference","LLN0$RP$urcb"}}};
        input.channels.append(channel);input.isolateChannelFailures=true;
        RuntimePointSource point;point.pointId="position";point.name="Position";point.type=RuntimePointType::SinglePoint;
        point.mmsInput={{"bindingId","position-input"},{"channelId","mms"},{"type","single_point"},
            {"key","FUNCTIONAL_LD/LLN0$ST$Mod$stVal"},{"domain","FUNCTIONAL_LD"},{"reference","LLN0$ST$Mod$stVal"},
            {"quality","LLN0$ST$Mod$q"},{"timestamp","LLN0$ST$Mod$t"}};
        input.points.append(point);
        QString error;
        const auto bundle=build(input,&error);
        QVERIFY2(bundle,qPrintable(error));
        QVERIFY(runtimeBundleHasMms(*bundle));
        auto decoded=PowerComm::ForwardModel::decodeRuntimeBundleModel(*bundle,&error);
        QVERIFY2(decoded,qPrintable(error));
        QCOMPARE(decoded->mmsResources.size(),1);
        QCOMPARE(decoded->model.channels.size(),2);
        auto projected=FrameworkAppRuntimeModelBuilder{}.validatedBundleInputs(*bundle,&error);
        QVERIFY2(projected,qPrintable(error));QCOMPARE(projected->bindings["position"].sourceProtocol,"iec61850");
    }
    void restrictedAndLegacyOutputsSurviveMixedBundleBlocks()
    {
        auto values=source(501,1);
        const auto makeDestination=[](const char *id,int port,bool restricted){QJsonObject settings{{"listenAddress","127.0.0.1"},{"port",port},{"commonAddress",1},{"maximumConnections",4},{"independentSessions",true},{"interrogationEnabled",true},{"clockSynchronizationEnabled",false},{"stationTimeZone","UTC"}};if(restricted)settings["allowedClientAddresses"]=QJsonArray{"192.0.2.1"};return QJsonObject{{"destinationId",id},{"name",id},{"nodeId","node"},{"enabled",true},{"protocol","iec104Server"},{"qualityLossPolicy","allowWithDiagnostic"},{"sendPolicy",QJsonObject{{"mode","onChange"},{"deadband",0},{"intervalMs",1000},{"durable",false}}},{"iec104Server",settings}};};
        QJsonObject config{{"schemaVersion",2},{"projectId","project"},{"destinations",QJsonArray{makeDestination("legacy",12404,false),makeDestination("limited",12405,true)}},{"mappings",QJsonArray{}},{"iec104Ranges",QJsonArray{}}};
        for(int i=0;i<values.points.size();++i)values.points[i].rangeOutputs.append({QString("out-%1").arg(i),"legacy",quint32(i+1),1,true});
        values.points[0].rangeOutputs.append({"limited-out","limited",1,1,true});values.forwardingConfigurationJson=QJsonDocument(config).toJson(QJsonDocument::Compact);
        QString error;const auto bundle=build(values,&error);QVERIFY2(bundle,qPrintable(error));QVERIFY(bundle->blocks.size()>1);
        const auto decoded=PowerComm::ForwardModel::decodeRuntimeBundleModel(*bundle,&error);QVERIFY2(decoded,qPrintable(error));QCOMPARE(decoded->model.schemaVersion,quint32(7));
    }
    void activationDeadlineScalesWithValidatedInputs()
    {
        const auto manifestFor = [](int channels, int pointsPerChannel) {
            RuntimeBundleManifest manifest;
            manifest.projectId="project"; manifest.revisionId="revision"; manifest.nodeId="node";
            manifest.sourceRowVersion=1; manifest.planSha256=QByteArray(64,'a'); manifest.schemaVersion=2;
            for (int c=0; c<channels; ++c) {
                const auto id=QString("p-%1").arg(c,3,10,QChar('0'));
                manifest.partitions.append({id,QString("channel-%1").arg(c),pointsPerChannel});
                for (int left=pointsPerChannel; left>0;) {
                    const int count=std::min(left,500);
                    manifest.blocks.append({id,QByteArray(64,'b'),1,count});
                    left-=count;
                }
            }
            return manifest;
        };
        const auto small=manifestFor(1,2);
        QVERIFY(validateRuntimeBundleManifest(small));
        QCOMPARE(runtimeBundleActivationTimeoutMs(small),122002);
        auto split=manifestFor(2,2); split.partitions[1].channelId=split.partitions[0].channelId;
        QVERIFY(validateRuntimeBundleManifest(split));
        QCOMPARE(runtimeBundleActivationTimeoutMs(split),122004);
        const auto large=manifestFor(80,2500);
        QVERIFY(validateRuntimeBundleManifest(large));
        QCOMPARE(runtimeBundleActivationTimeoutMs(large),480000);
        auto invalid=large; invalid.partitions[0].pointCount=-1;
        QCOMPARE(runtimeBundleActivationTimeoutMs(invalid),120000);
    }
    void manyExplicitForwardMappingsStayCanonical()
    {
        const int count=qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MAPPING_POINTS")>0
            ? qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MAPPING_POINTS"):1000;
        auto values=source(count,1);
        QJsonObject destination{{"destinationId","upstream"},{"name","Output"},{"nodeId","node"},
            {"enabled",true},{"protocol","iec104Server"},{"qualityLossPolicy","allowWithDiagnostic"},
            {"sendPolicy",QJsonObject{{"mode","onChange"},{"deadband",0},{"intervalMs",1000},{"durable",false}}},
            {"iec104Server",QJsonObject{{"listenAddress","127.0.0.1"},{"port",12404},{"commonAddress",1},
                {"maximumConnections",4},{"independentSessions",false},{"interrogationEnabled",true},
                {"clockSynchronizationEnabled",false},{"stationTimeZone","UTC"}}}};
        QJsonArray mappings;
        // Reverse mapping order to exercise canonical per-block filtering.
        for(int i=count-1;i>=0;--i)mappings.append(QJsonObject{{"mappingId",QString("mapping-%1").arg(i)},
            {"destinationId","upstream"},{"sourcePointId",values.points[i].pointId},{"sourceKind","acquired"},
            {"enabled",true},{"operation","direct"},{"scale",1},{"offset",0},
            {"iec104Address",QJsonObject{{"ioa",i+1},{"typeId",1}}}});
        values.forwardingConfigurationJson=QJsonDocument(QJsonObject{{"schemaVersion",1},{"projectId","project"},
            {"destinations",QJsonArray{destination}},{"mappings",mappings}}).toJson(QJsonDocument::Compact);
        QElapsedTimer timer;timer.start();QString error;RuntimePartitionPlan builtPlan;
        const auto bundle=FrameworkAppRuntimeModelBuilder{}.buildRealtimeBundle(values,u"revision",1,u"node",nullptr,&error,
            RuntimePartitionLimits::ExtendedPointsPerPartition,&builtPlan);
        const auto elapsed=timer.elapsed();QVERIFY2(bundle,qPrintable(error));
        const auto decoded=PowerComm::ForwardModel::decodeRuntimeBundleModel(*bundle,&error);QVERIFY2(decoded,qPrintable(error));
        QCOMPARE(decoded->model.mappings.size(),count);QCOMPARE(encodeRuntimePartitionPlan(builtPlan),encodeRuntimePartitionPlan(decoded->plan));
        const auto projection=FrameworkAppRuntimeModelBuilder{}.validatedBundleInputs(*bundle,&error);QVERIFY2(projection,qPrintable(error));
        QSet<QString> plannedIds;for(const auto &partition:builtPlan.partitions)for(const auto &point:partition.points)plannedIds.insert(point.pointId);
        QSet<QString> projectedIds;for(auto it=projection->bindings.cbegin();it!=projection->bindings.cend();++it)projectedIds.insert(it.key());
        QCOMPARE(plannedIds,projectedIds);QCOMPARE(plannedIds.size(),count);
        QCryptographicHash digest(QCryptographicHash::Sha256);digest.addData(encodeRuntimeBundleManifest(bundle->manifest));
        for(const auto &block:bundle->blocks)digest.addData(block);
        qInfo()<<"explicit mappings"<<count<<"build ms"<<elapsed<<"bundle sha256"<<digest.result().toHex();
    }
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
        for(int i=0;i<2;++i)values.points[i].rangeOutputs.append({QString("range-%1").arg(i, qEnvironmentVariableIsSet("POWERCOMMSCADA_TEST_LONG_IDS") ? 58 : 1, 10, QChar('0')),"upstream",quint32(i+1),1,true});
        values.forwardingConfigurationJson=QJsonDocument(configuration).toJson(QJsonDocument::Compact);
        QString error;const auto legacy=build(values,&error);QVERIFY2(legacy,qPrintable(error));
        configuration["schemaVersion"]=2;configuration["iec104Ranges"]=QJsonArray{};
        values.forwardingConfigurationJson=QJsonDocument(configuration).toJson(QJsonDocument::Compact);
        const auto current=build(values,&error);QVERIFY2(current,qPrintable(error));
        QCOMPARE(current->blocks,legacy->blocks); // Same committed schema-6 payloads and identities.
        configuration["iec104Ranges"]=QJsonArray{QJsonObject{{"rangeId","not-expanded"}}};
        values.forwardingConfigurationJson=QJsonDocument(configuration).toJson(QJsonDocument::Compact);
        QVERIFY(!build(values,&error));QCOMPARE(error,QString("RUNTIME_BUNDLE_FORWARDING_INVALID"));

        // Explicit mappings may be stored in a different order from points.
        // Filtering a block must keep their original order for canonical bytes.
        values.points[0].rangeOutputs.clear();values.points[1].rangeOutputs.clear();
        configuration["iec104Ranges"]=QJsonArray{};
        QJsonArray mappings;
        const QVector<int> sources{1,0,1};
        for (int n=0;n<sources.size();++n) mappings.append(QJsonObject{{"mappingId",QString("mapping-%1").arg(n)},
            {"destinationId","upstream"},{"sourcePointId",values.points[sources[n]].pointId},
            {"sourceKind","acquired"},{"enabled",true},{"operation","direct"},{"scale",1},{"offset",0},
            {"iec104Address",QJsonObject{{"ioa",n+1},{"typeId",1}}}});
        configuration["mappings"]=mappings;
        values.forwardingConfigurationJson=QJsonDocument(configuration).toJson(QJsonDocument::Compact);
        const auto explicitMappings=build(values,&error);QVERIFY2(explicitMappings,qPrintable(error));
        const auto decoded=PowerComm::ForwardModel::decodeRuntimeBundleModel(*explicitMappings,&error);
        QVERIFY2(decoded,qPrintable(error));QCOMPARE(decoded->model.mappings.size(),3);
        QCOMPARE(decoded->model.mappings[0].sourcePointId.value,values.points[1].pointId);
        QCOMPARE(decoded->model.mappings[1].sourcePointId.value,values.points[0].pointId);
        QCOMPARE(decoded->model.mappings[2].sourcePointId.value,values.points[1].pointId);
    }
    void optInExtendedPartitionBundle()
    {
        QString error;
        const int count=qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_EXTENDED_POINTS")==100000?100000:10000;
        RuntimePartitionPlan builtPlan;
        const auto bundle=FrameworkAppRuntimeModelBuilder{}.buildRealtimeBundle(source(count,1),u"revision",1,u"node",nullptr,&error,100000,&builtPlan);
        QVERIFY2(bundle,qPrintable(error));QCOMPARE(bundle->manifest.schemaVersion,2);
        QCOMPARE(bundle->manifest.partitions.size(),1);QCOMPARE(bundle->manifest.partitions.first().pointCount,count);
        QCOMPARE(bundle->blocks.size(),count/500);const auto manifest=encodeRuntimeBundleManifest(bundle->manifest);
        const auto decodedManifest=decodeRuntimeBundleManifest(manifest);QVERIFY(decodedManifest);QCOMPARE(decodedManifest->schemaVersion,2);
        QElapsedTimer timer;timer.start();
        const auto plan=FrameworkAppRuntimeModelBuilder{}.validatedBundlePlan(*bundle,&error);
        qInfo()<<"redundant full bundle decode ms"<<timer.elapsed()<<"points"<<count;
        QVERIFY2(plan,qPrintable(error));QCOMPARE(plan->schemaVersion,2);QCOMPARE(plan->partitions.first().points.size(),count);
        QCOMPARE(encodeRuntimePartitionPlan(builtPlan),encodeRuntimePartitionPlan(*plan));
        QCOMPARE(runtimePartitionPlanDigest(builtPlan),bundle->manifest.planSha256);
        auto invalid=source(0,1);RuntimePartitionPlan unchanged;unchanged.projectId="sentinel";
        QVERIFY(!FrameworkAppRuntimeModelBuilder{}.buildRealtimeBundle(invalid,u"revision",1,u"node",nullptr,&error,100000,&unchanged));
        QCOMPARE(unchanged.projectId,QString("sentinel"));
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
        const int count=qEnvironmentVariable("POWERCOMMSCADA_TEST_MAX_NAMES")=="full" ? 200000
            : qEnvironmentVariableIsSet("POWERCOMMSCADA_TEST_MAX_NAMES") ? 500
            : qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_EXTENDED_POINTS")==200000 ? 200000 : 100000;
        const int channelCount=count==500 ? 1 : 80;
        auto values=source(count,channelCount);
        QJsonObject destination{{"destinationId","upstream"},{"name","Output"},{"nodeId","node"},
            {"enabled",true},{"protocol","iec104Server"},{"qualityLossPolicy","allowWithDiagnostic"},
            {"sendPolicy",QJsonObject{{"mode","onChange"},{"deadband",0},{"intervalMs",1000},{"durable",false}}},
            {"iec104Server",QJsonObject{{"listenAddress","127.0.0.1"},{"port",12404},{"commonAddress",1},
                {"maximumConnections",4},{"independentSessions",false},{"interrogationEnabled",true},
                {"clockSynchronizationEnabled",false},{"stationTimeZone","UTC"}}}};
        values.forwardingConfigurationJson=QJsonDocument(QJsonObject{{"schemaVersion",1},{"projectId","project"},
            {"destinations",QJsonArray{destination}},{"mappings",QJsonArray{}}}).toJson(QJsonDocument::Compact);
        for(int i=0;i<values.points.size();++i)
            values.points[i].rangeOutputs.append({QString("range-%1").arg(i, qEnvironmentVariableIsSet("POWERCOMMSCADA_TEST_LONG_IDS") ? 58 : 1, 10, QChar('0')),"upstream",quint32(i+1),1,true});
        QString error;RuntimePartitionPlan builtPlan;
        const auto bundle=FrameworkAppRuntimeModelBuilder{}.buildRealtimeBundle(values,u"revision",1,u"node",nullptr,&error,
            RuntimePartitionLimits::ExtendedPointsPerPartition,&builtPlan);QVERIFY2(bundle,qPrintable(error));
        qsizetype totalBytes=0;for(const auto &block:bundle->blocks)totalBytes+=block.size();
        qInfo()<<"output bundle bytes"<<totalBytes<<"blocks"<<bundle->blocks.size()<<"build ms"<<timing.restart();
        const auto decoded=PowerComm::ForwardModel::decodeRuntimeBundleModel(*bundle,&error);
        QVERIFY2(decoded,qPrintable(error));QCOMPARE(decoded->model.channels.size(),channelCount+1);
        QCOMPARE(encodeRuntimePartitionPlan(builtPlan),encodeRuntimePartitionPlan(decoded->plan));
        QCOMPARE(decoded->model.points.size(),count*2);QCOMPARE(decoded->model.mappings.size(),count);
        qInfo()<<"output bundle decode ms"<<timing.restart();
        QCOMPARE(decoded->model.forwardRules.size(),channelCount);
        QCOMPARE(decoded->model.forwardRules.first().filter.pointIds.size(),count/channelCount);
        const auto projected=FrameworkAppRuntimeModelBuilder{}.validatedBundleInputs(*bundle,&error);
        QVERIFY2(projected,qPrintable(error));QCOMPARE(projected->bindings.size(),count);
        qInfo()<<"output bundle projection ms"<<timing.restart();
        PowerComm::App::ProjectRuntime runtime;QVERIFY(runtime.load(decoded->model,{}));
        qInfo()<<"output runtime load ms"<<timing.restart();
        values.points.last().rangeOutputs[0].ioa=1;
        QVERIFY(!build(values,&error));
        QVERIFY(error==QString("RUNTIME_BUNDLE_OUTPUT_DUPLICATE") || error==QString("FRAMEWORK_MODEL_STATIC_INVALID"));
    }
    void splitsOversizedLegalBlock()
    {
        auto values=source(500,1);
        QJsonObject destination{{"destinationId","upstream"},{"name","Output"},{"nodeId","node"},
            {"enabled",true},{"protocol","iec104Server"},{"qualityLossPolicy","allowWithDiagnostic"},
            {"sendPolicy",QJsonObject{{"mode","onChange"},{"deadband",0},{"intervalMs",1000},{"durable",false}}},
            {"iec104Server",QJsonObject{{"listenAddress","127.0.0.1"},{"port",12404},{"commonAddress",1},
                {"maximumConnections",4},{"independentSessions",false},{"interrogationEnabled",true},
                {"clockSynchronizationEnabled",false},{"stationTimeZone","UTC"}}}};
        values.forwardingConfigurationJson=QJsonDocument(QJsonObject{{"schemaVersion",1},{"projectId","project"},
            {"destinations",QJsonArray{destination}},{"mappings",QJsonArray{}}}).toJson(QJsonDocument::Compact);
        for(int i=0;i<values.points.size();++i) {
            auto &point=values.points[i];
            point.pointId=QString("p-%1").arg(i,62,10,QChar('0'));
            point.inputs[0].bindingId=QString("b-%1").arg(i,62,10,QChar('0'));
            point.name=QString(200,QChar(0x6d4b));
            point.rangeOutputs.append({QString("range-%1").arg(i,58,10,QChar('0')),"upstream",quint32(i+1),1,true});
        }
        QString error;const auto bundle=build(values,&error);QVERIFY2(bundle,qPrintable(error));
        QVERIFY(bundle->blocks.size()>1);
        for(const auto &block:bundle->blocks)QVERIFY(block.size()<=RuntimeBundleLimits::BlockBytes);
        const auto decoded=PowerComm::ForwardModel::decodeRuntimeBundleModel(*bundle,&error);
        QVERIFY2(decoded,qPrintable(error));QCOMPARE(decoded->model.points.size(),1000);
        QCOMPARE(decoded->model.mappings.size(),500);
    }
    void singleSourceWithOversizedOutputsFailsClosed()
    {
        auto values=source(1,1);
        QJsonObject destination{{"destinationId","upstream"},{"name","Output"},{"nodeId","node"},
            {"enabled",true},{"protocol","iec104Server"},{"qualityLossPolicy","allowWithDiagnostic"},
            {"sendPolicy",QJsonObject{{"mode","onChange"},{"deadband",0},{"intervalMs",1000},{"durable",false}}},
            {"iec104Server",QJsonObject{{"listenAddress","127.0.0.1"},{"port",12404},{"commonAddress",1},
                {"maximumConnections",4},{"independentSessions",false},{"interrogationEnabled",true},
                {"clockSynchronizationEnabled",false},{"stationTimeZone","UTC"}}}};
        QJsonArray mappings;
        for(int i=0;i<1500;++i) mappings.append(QJsonObject{{"mappingId",QString("m-%1").arg(i)},
            {"destinationId","upstream"},{"sourcePointId",values.points[0].pointId},
            {"sourceKind","acquired"},{"enabled",true},{"operation","direct"},{"scale",1},{"offset",0},
            {"iec104Address",QJsonObject{{"ioa",i+1},{"typeId",1}}}});
        values.forwardingConfigurationJson=QJsonDocument(QJsonObject{{"schemaVersion",1},{"projectId","project"},
            {"destinations",QJsonArray{destination}},{"mappings",mappings}}).toJson(QJsonDocument::Compact);
        QString error;QVERIFY(!build(values,&error));
        QCOMPARE(error,QString("RUNTIME_BUNDLE_SINGLE_POINT_TOO_LARGE"));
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
