#include "powercommscada/integration/forward/RuntimeModelBuilder.h"
#include "powercommscada/integration/forward/RuntimeModelValidator.h"
#include "powercommscada/project/ForwardingConfiguration.h"

#ifdef POWERCOMMSCADA_TEST_FRAMEWORK_APP_HEADERS
#include <powercomm/app/protocol/iprotocolendpoint.h>
#endif
#include <QJsonArray>
#include <QJsonDocument>
#include <QTest>

using namespace powercommscada::integration::forward_;
using namespace powercommscada::project;
namespace {
RuntimeModelSource source()
{
    RuntimeModelSource s;s.projectId="project-1";
    RuntimeIec104ChannelSource ch;ch.channelId="channel-1";ch.nodeId="node-1";ch.name="channel-1";ch.protocolId="iec104";ch.acquisitionRole=true;ch.enabled=true;ch.configured=true;ch.remoteAddress="127.0.0.1";ch.port=2404;ch.stationTimeZone="UTC";s.channels.append(ch);
    RuntimePointSource p;p.pointId="point-1";p.name=QStringLiteral("开关位置");p.type=RuntimePointType::SinglePoint;p.inputs.append({"binding-1","channel-1",1,30,true});s.points.append(p);return s;
}
ForwardingConfiguration configuration(ForwardingProtocol protocol=ForwardingProtocol::Iec104Server)
{
    ForwardingConfiguration c;c.projectId="project-1";
    ForwardingDestination d;d.destinationId="destination-1";d.name=QStringLiteral("上级主站");d.nodeId="node-1";d.enabled=true;d.protocol=protocol;d.qualityLossPolicy=ForwardingQualityLossPolicy::AllowWithDiagnostic;d.sendPolicy.mode=ForwardingSendMode::ChangeOrPeriodic;d.sendPolicy.deadband=2.0;
    ForwardingMapping m;m.mappingId="mapping-1";m.destinationId=d.destinationId;m.sourcePointId="point-1";m.enabled=true;
    if(protocol==ForwardingProtocol::Iec104Server){d.iec104Server=ForwardingIec104ServerSettings{};d.iec104Server->listenAddress="127.0.0.1";d.iec104Server->port=2405;m.iec104Address=ForwardingIec104Address{10,30};}
    else if(protocol==ForwardingProtocol::ModbusTcpServer){d.modbusTcpServer=ForwardingModbusTcpServerSettings{};d.modbusTcpServer->listenAddress="127.0.0.1";d.modbusTcpServer->port=1502;m.modbusAddress=ForwardingModbusAddress{};m.modbusAddress->table=ForwardingModbusTable::DiscreteInput;m.modbusAddress->valueEncoding=ForwardingModbusEncoding::Boolean;}
    else{d.udpSender=ForwardingUdpSenderSettings{};d.udpSender->remoteAddress="127.0.0.1";d.udpSender->remotePort=9000;d.udpSender->localAddress="127.0.0.1";m.udpAddress=ForwardingUdpAddress{"switch-position"};}
    c.destinations.append(d);c.mappings.append(m);return c;
}
RuntimeModelBuildResult build(RuntimeModelSource s,const ForwardingConfiguration&c,QStringView node=u"node-1")
{s.forwardingConfigurationJson=encodeForwardingConfiguration(c);return FrameworkAppRuntimeModelBuilder{}.build(s,node);}
QJsonObject model(const RuntimeModelBuildResult&r){return QJsonDocument::fromJson(r.modelJson).object();}
QSet<QString> ids(const QJsonArray&array){QSet<QString> out;for(const auto&v:array)out.insert(v.toObject().value("id").toString());return out;}
}
class ForwardingRuntimeModelTest final:public QObject {
    Q_OBJECT
private slots:
    void projectsRestrictedOutputWithNewSchema();
    void fiveRestrictedTargetsMayReuseIoa();
    void initTestCase(){if(!FrameworkAppRuntimeModelValidator{}.available())QSKIP("Framework/app validation is not linked");}
    void projectsThreeNativeOutputsWithoutDuplicatingAcquisition();
    void untimedOutputsPreserveTypesAndRejectSemanticMismatch();
    void projectsEv8000AndRejectsStrippedOrInvalidExtension();
    void calculatedSourcesUseSeparateExternalRoutesWithoutProtocolIdentity();
    void pureOutputModelHasNoInputIdentityAndEmptyModelsDoNotEstablishSources();
    void sourceAndDerivedIdentityRemainStableAcrossAddressAndNameChanges();
    void mixedStatusAndAnalogSendPoliciesKeepStatusDeadbandZero();
    void multipleSourceChannelsUseSeparateReachableGroups();
    void preservesDoublePointIntegerTypeInModbusAndUdp();
    void typedMonitoringRequiresMatchingSourceAndQualityConsent();
    void rejectsEndpointLoopDerivedCollisionAndCrossNodeSource();
    void rejectsUnspecifiedAcquisitionEndpointForActiveForwarding();
    void disabledAndUnassignedCandidatesDoNotEmitOutputs();
    void allNativeBudgetsIncludeDerivedOutputObjects();
    void projectsLargeSingleDestination();
};
void ForwardingRuntimeModelTest::projectsRestrictedOutputWithNewSchema()
{
    auto c=configuration();c.destinations[0].iec104Server->allowedClientAddresses={"192.0.2.4"};
    const auto result=build(source(),c);QVERIFY2(result.valid(),qPrintable(result.diagnosticCode));
    const auto json=model(result);QCOMPARE(json["schemaVersion"],QJsonValue(7));
    bool found=false;for(const auto &v:json["channels"].toArray()){const auto config=v.toObject()["config"].toObject();if(config["type"]==QJsonValue("iec104-server")){QCOMPARE(config["allowedClientAddresses"].toArray(),QJsonArray{QJsonValue("192.0.2.4")});found=true;}}QVERIFY(found);
    FrameworkAppRuntimeModelValidator validator;QVERIFY(validator.validate(result.modelJson).valid);
    auto invalid=json;invalid["schemaVersion"]=6;QVERIFY(!validator.validate(QJsonDocument(invalid).toJson(QJsonDocument::Compact)).valid);
}
void ForwardingRuntimeModelTest::fiveRestrictedTargetsMayReuseIoa()
{
    auto c=configuration();auto d=c.destinations.takeFirst();auto m=c.mappings.takeFirst();
    for(int i=0;i<5;++i){auto out=d;auto mapping=m;out.destinationId=QString("destination-%1").arg(i);out.iec104Server->port=quint16(2500+i);out.iec104Server->allowedClientAddresses={QString("192.0.2.%1").arg(i+1)};mapping.mappingId=QString("mapping-%1").arg(i);mapping.destinationId=out.destinationId;mapping.iec104Address->ioa=1;c.destinations.append(out);c.mappings.append(mapping);}
    QVERIFY(validateForwardingConfiguration(c));const auto result=build(source(),c);QVERIFY2(result.valid(),qPrintable(result.diagnosticCode));
    const auto json=model(result);QCOMPARE(json["schemaVersion"],QJsonValue(7));int outputs=0;for(const auto&v:json["bindings"].toArray()){const auto binding=v.toObject();if(binding["mode"]==QJsonValue(1)){QCOMPARE(binding["address"].toObject()["ioa"],QJsonValue(1));++outputs;}}QCOMPARE(outputs,5);
}
void ForwardingRuntimeModelTest::calculatedSourcesUseSeparateExternalRoutesWithoutProtocolIdentity()
{
    auto s=source();s.points[0].type=RuntimePointType::Analog;s.points[0].unit="kV";s.points[0].inputs[0].typeId=36;RuntimePointSource p;p.pointId="calculated";p.name="calculated";p.type=RuntimePointType::Analog;p.unit="kV";s.points.append(p);
    const QJsonObject definition{{"pointId",p.pointId},{"valueType","float64"},{"unit","kV"},{"maxSkewMillis",100},{"inputs",QJsonArray{QJsonObject{{"pointId","point-1"},{"nodeId","node-1"},{"valueType","float64"},{"unit","kV"},{"maxAgeMillis",1000}}}},{"expression",QJsonObject{{"op","ref"},{"pointId","point-1"}}}};
    s.calculationJson=QJsonDocument(QJsonObject{{"schemaVersion",1},{"projectId","project-1"},{"revisionId","r"},{"definitions",QJsonArray{definition}}}).toJson(QJsonDocument::Compact);auto c=configuration(ForwardingProtocol::UdpSender);c.mappings[0].sourcePointId=p.pointId;c.mappings[0].sourceKind="calculated";c.mappings[0].expectedPointType=LogicalPointType::Analog;
    auto result=build(s,c);QVERIFY2(result.valid(),qPrintable(result.diagnosticCode));const auto json=model(result);QVERIFY(json["forwardRules"].toArray().isEmpty());const auto routes=json["scadaDerivedInputs"].toObject()["routes"].toArray();QCOMPARE(routes.size(),1);const auto route=routes[0].toObject();QCOMPARE(route["pointId"],QJsonValue("calculated"));QCOMPARE(route["routeId"].toString(),forwardingRuntimeId(u"external",u"project-1",{},u"calculated"));QCOMPARE(route["outputs"].toArray()[0].toObject()["sourceChannelId"],QJsonValue(""));int inputs=0;for(const auto &v:json["bindings"].toArray())if(v.toObject()["mode"]==QJsonValue(0)){++inputs;QVERIFY(v.toObject()["pointId"]!=QJsonValue("calculated"));}QCOMPARE(inputs,1);
    QByteArray canonical;QVERIFY(FrameworkAppRuntimeModelValidator{}.canonicalize(result.modelJson,&canonical));QCOMPARE(canonical,result.modelJson);
    s.points.last().inputs.append({"fake","channel-1",4,36,true});QVERIFY(!build(s,c).valid());s.points.last().inputs.clear();s.calculationJson.clear();QVERIFY(!build(s,c).valid());
}

void ForwardingRuntimeModelTest::pureOutputModelHasNoInputIdentityAndEmptyModelsDoNotEstablishSources()
{
    auto s=source();s.points[0].type=RuntimePointType::Analog;s.points[0].unit="kV";s.points[0].inputs[0].typeId=36;
    RuntimePointSource p;p.pointId="calculated";p.name="calculated";p.type=RuntimePointType::Analog;p.unit="kV";s.points.append(p);
    const QJsonObject definition{{"pointId",p.pointId},{"valueType","float64"},{"unit","kV"},{"maxSkewMillis",100},{"inputs",QJsonArray{QJsonObject{{"pointId","point-1"},{"nodeId","node-1"},{"valueType","float64"},{"unit","kV"},{"maxAgeMillis",1000}}}},{"expression",QJsonObject{{"op","ref"},{"pointId","point-1"}}}};
    s.calculationJson=QJsonDocument(QJsonObject{{"schemaVersion",1},{"projectId","project-1"},{"revisionId","r"},{"definitions",QJsonArray{definition}}}).toJson(QJsonDocument::Compact);
    auto c=configuration(ForwardingProtocol::UdpSender);c.destinations[0].nodeId="output-node";c.mappings[0].sourcePointId=p.pointId;c.mappings[0].sourceKind="calculated";c.mappings[0].expectedPointType=LogicalPointType::Analog;
    const auto result=build(s,c,u"output-node");QVERIFY2(result.valid(),qPrintable(result.diagnosticCode));
    const auto json=model(result);QCOMPARE(json["channels"].toArray().size(),1);QVERIFY(json["forwardRules"].toArray().isEmpty());
    for(const auto &v:json["bindings"].toArray())QCOMPARE(v.toObject()["mode"],QJsonValue(1));
    QHash<QString,PublishedInputBinding> inputs;FrameworkAppRuntimeModelValidator validator;
    QVERIFY(validator.inputBindings(result.modelJson,&inputs));QVERIFY(inputs.isEmpty());
    auto invalid=json;invalid.remove("scadaDerivedInputs");QVERIFY(!validator.inputBindings(QJsonDocument(invalid).toJson(QJsonDocument::Compact),&inputs));
    invalid=json;invalid["scadaDerivedInputs"]=QJsonObject{{"schemaVersion",1},{"routes",QJsonArray{}}};QVERIFY(!validator.inputBindings(QJsonDocument(invalid).toJson(QJsonDocument::Compact),&inputs));
    invalid=json;for(const auto &key:{"points","channels","bindings","mappings","mappingGroups","forwardRules"})invalid[key]=QJsonArray{};
    invalid.remove("scadaDerivedInputs");QVERIFY(!validator.inputBindings(QJsonDocument(invalid).toJson(QJsonDocument::Compact),&inputs));
    invalid=json;auto extension=invalid["scadaDerivedInputs"].toObject();auto routes=extension["routes"].toArray();auto route=routes[0].toObject();route["pointId"]="missing-point";routes[0]=route;extension["routes"]=routes;invalid["scadaDerivedInputs"]=extension;
    QVERIFY(!validator.inputBindings(QJsonDocument(invalid).toJson(QJsonDocument::Compact),&inputs));
    s.points[0].inputs[0].typeId=35;s.points.last().type=RuntimePointType::Analog;
    auto integerDefinition=definition;integerDefinition["valueType"]="int64";auto declaredInputs=integerDefinition["inputs"].toArray();auto declaredInput=declaredInputs[0].toObject();declaredInput["valueType"]="int64";declaredInputs[0]=declaredInput;integerDefinition["inputs"]=declaredInputs;
    s.calculationJson=QJsonDocument(QJsonObject{{"schemaVersion",1},{"projectId","project-1"},{"revisionId","r"},{"definitions",QJsonArray{integerDefinition}}}).toJson(QJsonDocument::Compact);
    const auto integer=build(s,c,u"output-node");QVERIFY2(integer.valid(),qPrintable(integer.diagnosticCode));QVERIFY(validator.inputBindings(integer.modelJson,&inputs));QVERIFY(inputs.isEmpty());
}

void ForwardingRuntimeModelTest::projectsEv8000AndRejectsStrippedOrInvalidExtension()
{
    auto c=configuration(ForwardingProtocol::UdpSender);auto &settings=*c.destinations[0].udpSender;settings.payloadProfileId="ev8000.point.v1";settings.stationId=0;settings.timestampZone="Asia/Shanghai";settings.missingSourceTime="sendTime";c.mappings[0].udpAddress->monitorIndex=42;
    auto result=build(source(),c);QVERIFY2(result.valid(),qPrintable(result.diagnosticCode));auto json=model(result);const auto extension=json["ev8000Outputs"].toObject();const auto channels=extension["channels"].toArray();QCOMPARE(channels.size(),1);const auto channel=channels[0].toObject();QCOMPARE(channel["profile"],QJsonValue("ev8000.point.v1"));QCOMPARE(channel["stationId"],QJsonValue(0));QCOMPARE(channel["mappings"].toArray()[0].toObject()["monitorIndex"],QJsonValue(42));
    FrameworkAppRuntimeModelValidator validator;QByteArray canonical;QVERIFY(validator.canonicalize(result.modelJson,&canonical));QCOMPARE(canonical,result.modelJson);
    auto invalid=json;invalid.remove("ev8000Outputs");QVERIFY(!validator.validate(QJsonDocument(invalid).toJson(QJsonDocument::Compact)).valid);
    invalid=json;auto nativeChannels=invalid["channels"].toArray();for(qsizetype i=0;i<nativeChannels.size();++i){auto native=nativeChannels[i].toObject();if(native["id"]!=channel["channelId"])continue;auto config=native["config"].toObject();config["payloadProfileId"]="powercomm.point.v1";native["config"]=config;nativeChannels[i]=native;}invalid["channels"]=nativeChannels;QVERIFY(!validator.validate(QJsonDocument(invalid).toJson(QJsonDocument::Compact)).valid);
    auto legacy=configuration(ForwardingProtocol::UdpSender);legacy.mappings[0].udpAddress->key="ev8000:legacy-key";QVERIFY(build(source(),legacy).valid());
    invalid=json;auto ext=extension;auto cs=channels;auto ch=channel;auto maps=ch["mappings"].toArray();auto m=maps[0].toObject();m["monitorIndex"]=-1;maps[0]=m;ch["mappings"]=maps;cs[0]=ch;ext["channels"]=cs;invalid["ev8000Outputs"]=ext;QVERIFY(!validator.validate(QJsonDocument(invalid).toJson(QJsonDocument::Compact)).valid);
}

void ForwardingRuntimeModelTest::untimedOutputsPreserveTypesAndRejectSemanticMismatch()
{
    for (int type : {1, 13}) {
        auto s=source(); auto c=configuration();
        s.points[0].inputs[0].typeId=type;
        c.mappings[0].iec104Address->typeId=type;
        if(type==13){s.points[0].type=RuntimePointType::Analog;c.mappings[0].expectedPointType=LogicalPointType::Analog;c.mappings[0].operation=ForwardingOperation::ScaleOffset;c.mappings[0].scale=2;}
        auto r=build(s,c);QVERIFY2(r.valid(),qPrintable(r.diagnosticCode));
        QByteArray canonical;QVERIFY(FrameworkAppRuntimeModelValidator{}.canonicalize(r.modelJson,&canonical));
        int outputs=0;
        for(const auto &v:model(r)["bindings"].toArray()) {const auto b=v.toObject();if(b["mode"].toInt()==1){++outputs;QCOMPARE(b["address"].toObject()["typeId"].toInt(),type);}}
        QCOMPARE(outputs,1);
        c.mappings[0].iec104Address->typeId=type==1?13:1;QVERIFY(!validateForwardingConfiguration(c));
    }
}
void ForwardingRuntimeModelTest::projectsThreeNativeOutputsWithoutDuplicatingAcquisition()
{
    for(auto protocol:{ForwardingProtocol::Iec104Server,ForwardingProtocol::ModbusTcpServer,ForwardingProtocol::UdpSender}){
        auto result=build(source(),configuration(protocol));QVERIFY2(result.valid(),qPrintable(result.diagnosticCode));auto json=model(result);QCOMPARE(json["channels"].toArray().size(),2);QCOMPARE(json["points"].toArray().size(),2);QCOMPARE(json["mappings"].toArray().size(),1);QCOMPARE(json["mappingGroups"].toArray().size(),1);QCOMPARE(json["forwardRules"].toArray().size(),1);
        int inputs=0,outputs=0;for(const auto&v:json["bindings"].toArray()){auto b=v.toObject();if(b["mode"].toInt()==0){++inputs;QCOMPARE(b["pointId"].toString(),"point-1");QCOMPARE(b["id"].toString(),"binding-1");}else{++outputs;QVERIFY(b["pointId"].toString()!="point-1");}}
        QCOMPARE(inputs,1);QCOMPARE(outputs,1);QCOMPARE(json["forwardConflictPolicy"].toInt(),0);QVERIFY(FrameworkAppRuntimeModelValidator{}.validate(result.modelJson).valid);
    }
}
void ForwardingRuntimeModelTest::sourceAndDerivedIdentityRemainStableAcrossAddressAndNameChanges()
{
    auto s=source();auto c=configuration();auto first=build(s,c);QVERIFY2(first.valid(),qPrintable(first.diagnosticCode));s.channels[0].remoteAddress="127.0.0.2";s.points[0].name=QStringLiteral("重新命名");s.points[0].inputs[0].ioa=2;c.destinations[0].name=QStringLiteral("新去向名称");c.mappings[0].iec104Address->ioa=20;auto second=build(s,c);QVERIFY2(second.valid(),qPrintable(second.diagnosticCode));
    for(const auto&field:{"channels","points","bindings","mappings","mappingGroups","forwardRules"})QCOMPARE(ids(model(first)[field].toArray()),ids(model(second)[field].toArray()));
    QVERIFY(ids(model(first)["points"].toArray()).contains(forwardingRuntimeId(u"point",u"project-1",u"destination-1",u"mapping-1")));
}
void ForwardingRuntimeModelTest::mixedStatusAndAnalogSendPoliciesKeepStatusDeadbandZero()
{
    auto s=source();RuntimePointSource p;p.pointId="analog-1";p.name="analog";p.unit="kV";p.type=RuntimePointType::Analog;p.inputs.append({"analog-binding","channel-1",2,36,true});s.points.append(p);
    auto c=configuration();ForwardingMapping m;m.mappingId="analog-map";m.destinationId="destination-1";m.sourcePointId=p.pointId;m.expectedPointType=LogicalPointType::Analog;m.enabled=true;m.operation=ForwardingOperation::ScaleOffset;m.scale=2.0;m.offset=-1.0;m.iec104Address=ForwardingIec104Address{11,36};c.mappings.append(m);
    auto result=build(s,c);QVERIFY2(result.valid(),qPrintable(result.diagnosticCode));auto json=model(result);QCOMPARE(json["mappingGroups"].toArray().size(),2);QCOMPARE(json["forwardRules"].toArray().size(),2);
    QHash<QString,double> deadbands;for(const auto&v:json["forwardRules"].toArray()){const auto r=v.toObject();deadbands.insert(r["mappingGroupId"].toString(),r["sendPolicy"].toObject()["deadband"].toDouble());QCOMPARE(r["sendPolicy"].toObject()["durable"].toBool(),false);}
    for(const auto&v:json["mappings"].toArray()){const auto mapping=v.toObject();QCOMPARE(deadbands.value(mapping["groupId"].toString()),mapping["sourcePointId"].toString()=="point-1"?0.0:2.0);if(mapping["sourcePointId"]=="analog-1"){QCOMPARE(mapping["scale"].toDouble(),2.0);QCOMPARE(mapping["offset"].toDouble(),-1.0);}}
}
void ForwardingRuntimeModelTest::multipleSourceChannelsUseSeparateReachableGroups()
{
    auto s=source();auto ch=s.channels[0];ch.channelId="channel-2";ch.port=2406;s.channels.append(ch);auto p=s.points[0];p.pointId="point-2";p.inputs[0].bindingId="binding-2";p.inputs[0].channelId=ch.channelId;s.points.append(p);auto c=configuration();auto m=c.mappings[0];m.mappingId="mapping-2";m.sourcePointId=p.pointId;m.iec104Address->ioa=11;c.mappings.append(m);
    auto result=build(s,c);QVERIFY2(result.valid(),qPrintable(result.diagnosticCode));auto json=model(result);QCOMPARE(json["mappingGroups"].toArray().size(),2);QSet<QString> sources;for(const auto&v:json["forwardRules"].toArray())sources.insert(v.toObject()["sourceChannelId"].toString());QCOMPARE(sources,QSet<QString>({"channel-1","channel-2"}));
}
void ForwardingRuntimeModelTest::preservesDoublePointIntegerTypeInModbusAndUdp()
{
    auto s=source();s.points[0].type=RuntimePointType::DoublePoint;s.points[0].inputs[0].typeId=31;
    for(auto protocol:{ForwardingProtocol::ModbusTcpServer,ForwardingProtocol::UdpSender}){auto c=configuration(protocol);auto&m=c.mappings[0];m.expectedPointType=LogicalPointType::DoublePoint;if(m.modbusAddress){m.modbusAddress->table=ForwardingModbusTable::InputRegister;m.modbusAddress->valueEncoding=ForwardingModbusEncoding::UInt16;}
        auto result=build(s,c);QVERIFY2(result.valid(),qPrintable(result.diagnosticCode));for(const auto&v:model(result)["points"].toArray()){const auto p=v.toObject();QCOMPARE(p["kind"].toInt(),0);QCOMPARE(p["valueType"].toInt(),1);}QCOMPARE(model(result)["mappings"].toArray()[0].toObject()["operation"].toInt(),0);QCOMPARE(model(result)["forwardRules"].toArray()[0].toObject()["sendPolicy"].toObject()["deadband"].toDouble(),0.0);
    }
}
void ForwardingRuntimeModelTest::typedMonitoringRequiresMatchingSourceAndQualityConsent()
{
    auto s=source();auto c=configuration();RuntimeModelBuildResult result;
    for(const int ti:{3,31,11,35,15,37}) {
        const bool dual=ti==3||ti==31,counter=ti==15||ti==37;
        s.points[0].type=dual?RuntimePointType::DoublePoint:counter?RuntimePointType::Counter:RuntimePointType::Analog;
        s.points[0].inputs[0].typeId=ti;
        c.mappings[0].expectedPointType=dual?LogicalPointType::DoublePoint:counter?LogicalPointType::Counter:LogicalPointType::Analog;
        c.mappings[0].iec104Address->typeId=ti;result=build(s,c);
#ifdef POWERCOMM_APP_IEC104_TYPED_MONITORING_V1
        QVERIFY2(result.valid(),qPrintable(result.diagnosticCode));
#else
        QVERIFY(!result.valid());QCOMPARE(result.diagnosticCode,"MODEL_FORWARD_TYPED_IEC104_SDK_REQUIRED");
#endif
    }
#ifdef POWERCOMM_APP_IEC104_TYPED_MONITORING_V1
    s.points[0].inputs[0].typeId=15;result=build(s,c);
    QVERIFY(!result.valid());QCOMPARE(result.diagnosticCode,"MODEL_FORWARD_OUTPUT_SOURCE_TIME_REQUIRED");
#endif
    c=configuration(ForwardingProtocol::ModbusTcpServer);c.destinations[0].qualityLossPolicy=ForwardingQualityLossPolicy::Reject;result=build(source(),c);QVERIFY(!result.valid());QCOMPARE(result.diagnosticCode,"MODEL_FORWARD_QUALITY_LOSS_REQUIRES_CONFIRMATION");
}
void ForwardingRuntimeModelTest::rejectsEndpointLoopDerivedCollisionAndCrossNodeSource()
{
    auto s=source();auto c=configuration();c.destinations[0].iec104Server->port=2404;auto result=build(s,c);QVERIFY(!result.valid());QCOMPARE(result.diagnosticCode,"MODEL_FORWARD_ENDPOINT_LOOP");
    c=configuration();RuntimePointSource reserved;reserved.pointId=forwardingRuntimeId(u"point",u"project-1",u"destination-1",u"mapping-1");reserved.type=RuntimePointType::SinglePoint;s.points.append(reserved);result=build(s,c);QVERIFY(!result.valid());QCOMPARE(result.diagnosticCode,"MODEL_FORWARDING_ID_COLLISION");
    s=source();s.channels[0].nodeId="node-2";result=build(s,c);QVERIFY(!result.valid());
}
void ForwardingRuntimeModelTest::disabledAndUnassignedCandidatesDoNotEmitOutputs()
{
    auto s=source();auto c=configuration();c.destinations[0].enabled=false;c.destinations[0].nodeId.clear();auto result=build(s,c);QVERIFY2(result.valid(),qPrintable(result.diagnosticCode));QCOMPARE(model(result)["channels"].toArray().size(),1);QCOMPARE(model(result)["points"].toArray().size(),1);QVERIFY(model(result)["mappings"].toArray().isEmpty());
    c=configuration();c.mappings[0].enabled=false;result=build(s,c);QVERIFY(!result.valid());QCOMPARE(result.diagnosticCode,"MODEL_FORWARD_DESTINATION_HAS_NO_ENABLED_MAPPINGS");
}
void ForwardingRuntimeModelTest::rejectsUnspecifiedAcquisitionEndpointForActiveForwarding()
{
    for(const auto&remote:{QStringLiteral("0.0.0.0"),QStringLiteral("::")}){
        auto s=source();auto c=configuration();s.channels[0].remoteAddress=remote;
        // The literal listener differs, so the old remote==listen loop test
        // would allow an unspecified remote that can resolve locally.
        c.destinations[0].iec104Server->port=s.channels[0].port;
        const auto result=build(s,c);QVERIFY(!result.valid());
        QCOMPARE(result.diagnosticCode,"MODEL_FORWARD_SOURCE_INVALID");
    }
}
void ForwardingRuntimeModelTest::allNativeBudgetsIncludeDerivedOutputObjects()
{
    auto s=source();auto c=configuration();
    // The capacity threshold moved to 200k independently of the type projection.
    auto oversized=s;oversized.points.resize(MaximumForwardingMappings+1);
    auto result=build(oversized,c);QVERIFY(!result.valid());QCOMPARE(result.diagnosticCode,"MODEL_SOURCE_LIMIT_EXCEEDED");
    for(int i=2;i<=40000;++i){auto p=s.points[0];p.pointId=QStringLiteral("point-%1").arg(i);p.inputs[0].bindingId=QStringLiteral("binding-%1").arg(i);p.inputs[0].ioa=quint32(i);s.points.append(p);}
    result=build(s,c);QVERIFY2(result.valid(),qPrintable(result.diagnosticCode));QCOMPARE(model(result)["points"].toArray().size(),40001);
}
void ForwardingRuntimeModelTest::projectsLargeSingleDestination()
{
    auto s=source();auto c=configuration();
    for(int i=2;i<=1252;++i){auto p=s.points[0];p.pointId=QStringLiteral("point-%1").arg(i);p.inputs[0].bindingId=QStringLiteral("binding-%1").arg(i);p.inputs[0].ioa=quint32(i);s.points.append(p);auto m=c.mappings[0];m.mappingId=QStringLiteral("mapping-%1").arg(i);m.sourcePointId=p.pointId;m.iec104Address->ioa=quint32(i+10);c.mappings.append(m);}
    QVERIFY(validateForwardingConfiguration(c));const auto result=build(s,c);QVERIFY2(result.valid(),qPrintable(result.diagnosticCode));QCOMPARE(model(result)["mappings"].toArray().size(),1252);
    for(int i=1253;i<=40001;++i){auto m=c.mappings[0];m.mappingId=QStringLiteral("mapping-%1").arg(i);m.sourcePointId=QStringLiteral("point-%1").arg(i);m.iec104Address->ioa=quint32(i+10);c.mappings.append(m);}
    QVERIFY(validateForwardingConfiguration(c));
    c.mappings.resize(MaximumForwardingMappings+1);
    QVERIFY(!validateForwardingConfiguration(c));
}
QTEST_GUILESS_MAIN(ForwardingRuntimeModelTest)
#include "test_forwarding_runtime_model.moc"
