#include "powercommscada/project/ForwardingConfiguration.h"
#include "powercommscada/project/ForwardingConfigurationPackageCodec.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTest>
#include <limits>

using namespace powercommscada::project;
namespace control = powercommscada::control;
namespace {
ForwardingConfiguration sample()
{
    ForwardingConfiguration c;c.projectId="project-1";
    ForwardingDestination d;d.destinationId="upstream-1";d.name=QStringLiteral("上级主站");d.nodeId="node-1";d.enabled=true;d.iec104Server=ForwardingIec104ServerSettings{};d.qualityLossPolicy=ForwardingQualityLossPolicy::AllowWithDiagnostic;c.destinations.append(d);
    ForwardingMapping m;m.mappingId="mapping-1";m.destinationId=d.destinationId;m.sourcePointId="point-1";m.enabled=true;m.iec104Address=ForwardingIec104Address{10,30};c.mappings.append(m);return c;
}
QByteArray bytes(const QJsonObject&o){return QJsonDocument(o).toJson(QJsonDocument::Compact);}
LogicalPoint point(LogicalPointType type,quint8 asdu)
{LogicalPoint p;p.projectId="project-1";p.revisionId="draft-1";p.pointId="point-1";p.name="point";p.type=type;p.iec104Inputs.append({"input-1","channel-1",1,asdu,true});return p;}
void useModbus(ForwardingConfiguration&c)
{auto&d=c.destinations[0];d.protocol=ForwardingProtocol::ModbusTcpServer;d.iec104Server.reset();d.modbusTcpServer=ForwardingModbusTcpServerSettings{};auto&m=c.mappings[0];m.iec104Address.reset();m.modbusAddress=ForwardingModbusAddress{};m.modbusAddress->table=ForwardingModbusTable::Coil;m.modbusAddress->valueEncoding=ForwardingModbusEncoding::Boolean;}
}
class ForwardingConfigurationTest final:public QObject {
    Q_OBJECT
private slots:
    void allowedClientsRoundTripAndRejectInvalid();
    void untimedAddressesRoundTripAndPreserveNumericFamilies();
    void strictBoundedIdentityAndLosslessRoundTrip();
    void longIdentifierConfigurationAndBackupExceedFormerLimit();
    void rejectsUnknownFieldsWrongTypesAndUnsupportedControl();
    void bindingsReserveAddressesEvenWhenDisabled();
    void rejectsOverlappingModbusRangesAndListenerEndpoints();
    void doublePointRetainsRawSemanticsAndCannotInvert();
    void integerAnalogCannotPassThroughDoubleTransformation();
    void typedProtocolsAndSendPoliciesAreBoundedAndNoControl();
    void sourceReferencesDistinguishUnassignedDisabledAndActive();
    void validatesRecordReceiptsAndStableDerivedIds();
    void everyObjectBudgetIncludesDisabledConfiguration();
    void ev8000ProfileRoundTripAndSafety();
    void boundedRangesPreserveIdentityAndRejectCollisions();
    void stagedControlMetadataRoundTripsWithoutAuthority();
};
void ForwardingConfigurationTest::allowedClientsRoundTripAndRejectInvalid()
{
    auto c=sample(); auto &s=*c.destinations[0].iec104Server;
    const auto legacy=encodeForwardingConfiguration(c);QVERIFY(!legacy.contains("allowedClientAddresses"));
    s.allowedClientAddresses={"192.0.2.1","2001:db8::1"};QString error;
    QVERIFY2(validateForwardingConfiguration(c,&error),qPrintable(error));
    const auto encoded=encodeForwardingConfiguration(c);ForwardingConfiguration decoded;
    QVERIFY2(decodeForwardingConfiguration(encoded,&decoded,&error),qPrintable(error));
    QCOMPARE(decoded.destinations[0].iec104Server->allowedClientAddresses,s.allowedClientAddresses);
    for(const auto &bad:QStringList{"0.0.0.0","::","239.1.1.1","not-ip"}){s.allowedClientAddresses={bad};QVERIFY(!validateForwardingConfiguration(c));}
    s.allowedClientAddresses={"127.0.0.1","::ffff:127.0.0.1"};QVERIFY(!validateForwardingConfiguration(c));
    auto json=forwardingConfigurationToJson(sample());auto destinations=json["destinations"].toArray();auto destination=destinations[0].toObject();auto settings=destination["iec104Server"].toObject();settings["allowedClientAddresses"]=QJsonArray{};destination["iec104Server"]=settings;destinations[0]=destination;json["destinations"]=destinations;QVERIFY(!decodeForwardingConfiguration(bytes(json),&decoded));
}
void ForwardingConfigurationTest::longIdentifierConfigurationAndBackupExceedFormerLimit()
{
    auto c=sample(); c.destinations[0].destinationId=QString(64,QChar('d')); auto templateMapping=c.mappings[0];templateMapping.destinationId=c.destinations[0].destinationId; c.mappings.clear(); c.mappings.reserve(200000);
    for(int i=0;i<200000;++i){auto m=templateMapping;const auto suffix=QStringLiteral("%1").arg(i,6,10,QChar('0'));m.mappingId=QString(58,QChar('m'))+suffix;m.sourcePointId=QString(58,QChar('p'))+suffix;m.iec104Address->ioa=quint32(i+1);c.mappings.append(std::move(m));}
    QString error; QVERIFY2(validateForwardingConfiguration(c,&error),qPrintable(error));
    const auto data=encodeForwardingConfiguration(c);qInfo()<<"encoded bytes"<<data.size();QVERIFY(data.size()>64*1024*1024);QVERIFY(data.size()<MaximumForwardingConfigurationBytes);
    ForwardingConfiguration decoded;QVERIFY2(decodeForwardingConfiguration(data,&decoded,&error),qPrintable(error));QCOMPARE(decoded.mappings.size(),qsizetype(200000));
    decoded={};c={};
    ForwardingConfigurationRecord original{"project-1","revision-1",1,data,QCryptographicHash::hash(data,QCryptographicHash::Sha256)};
    const auto archive=ForwardingConfigurationPackageCodec::encode(original);QVERIFY(!archive.isEmpty());
    ForwardingConfigurationRecord restored;QVERIFY2(ForwardingConfigurationPackageCodec::decode(archive,ProjectPackageImportMode::BackupRestore,{},&restored,&error),qPrintable(error));
    QCOMPARE(restored.configurationJson,data);QCOMPARE(restored.sha256,original.sha256);
}
void ForwardingConfigurationTest::strictBoundedIdentityAndLosslessRoundTrip()
{
    QVERIFY(isForwardingIdentifier(QString(64,'a')));QVERIFY(!isForwardingIdentifier(QString(65,'a')));QVERIFY(!isForwardingIdentifier(u"a\n"));QVERIFY(!isForwardingIdentifier(u"_a"));
    auto c=sample();QString error;QVERIFY2(validateForwardingConfiguration(c,&error),qPrintable(error));auto data=encodeForwardingConfiguration(c);ForwardingConfiguration decoded;QVERIFY2(decodeForwardingConfiguration(data,&decoded,&error),qPrintable(error));QCOMPARE(encodeForwardingConfiguration(decoded),data);
    c.mappings[0].expectedPointType=LogicalPointType::Analog;c.mappings[0].iec104Address->typeId=36;c.mappings[0].operation=ForwardingOperation::ScaleOffset;c.mappings[0].scale=0.12345678901234567;c.mappings[0].offset=-1.2345678901234567;
    QVERIFY(decodeForwardingConfiguration(encodeForwardingConfiguration(c),&decoded));QCOMPARE(decoded.mappings[0].scale,c.mappings[0].scale);QCOMPARE(decoded.mappings[0].offset,c.mappings[0].offset);
}
void ForwardingConfigurationTest::rejectsUnknownFieldsWrongTypesAndUnsupportedControl()
{
    auto o=forwardingConfigurationToJson(sample());ForwardingConfiguration decoded;QString error;
    o.insert("approved",true);QVERIFY(!decodeForwardingConfiguration(bytes(o),&decoded,&error));QVERIFY(!error.isEmpty());o.remove("approved");
    auto ds=o["destinations"].toArray();auto d=ds[0].toObject();auto settings=d["iec104Server"].toObject();settings["port"]="2404";d["iec104Server"]=settings;ds[0]=d;o["destinations"]=ds;QVERIFY(!decodeForwardingConfiguration(bytes(o),&decoded));
    auto c=sample();c.mappings[0].iec104Address->typeId=45;QVERIFY(!validateForwardingConfiguration(c));c=sample();c.destinations[0].iec104Server->clockSynchronizationEnabled=true;QVERIFY(!validateForwardingConfiguration(c));
    c=sample();c.destinations[0].iec104Server->stationTimeZone="unknown/timezone";QVERIFY(!validateForwardingConfiguration(c));
    c=sample();c.destinations[0].sendPolicy.durable=true;QVERIFY(!validateForwardingConfiguration(c));
    c=sample();c.mappings[0].scale=std::numeric_limits<double>::infinity();QVERIFY(!validateForwardingConfiguration(c));QVERIFY(encodeForwardingConfiguration(c).isEmpty());
}
void ForwardingConfigurationTest::untimedAddressesRoundTripAndPreserveNumericFamilies()
{
    for(int type:{1,13}) {
        auto c=sample();auto &m=c.mappings[0];m.iec104Address->typeId=type;
        if(type==13)m.expectedPointType=LogicalPointType::Analog;
        ForwardingConfiguration decoded;QVERIFY(decodeForwardingConfiguration(encodeForwardingConfiguration(c),&decoded));
        QCOMPARE(decoded.mappings[0].iec104Address->typeId,type);
        QVERIFY(validateForwardingSourcePoint(m,point(m.expectedPointType,type)));
        if(type==13)QVERIFY(!validateForwardingSourcePoint(m,point(LogicalPointType::Analog,11)));
    }
}
void ForwardingConfigurationTest::bindingsReserveAddressesEvenWhenDisabled()
{
    auto c=sample();auto m=c.mappings[0];m.mappingId="mapping-2";m.enabled=false;m.sourcePointId="point-2";m.iec104Address->typeId=31;m.expectedPointType=LogicalPointType::DoublePoint;c.mappings.append(m);
    QVERIFY(!validateForwardingConfiguration(c));c.mappings[1].iec104Address->ioa=11;QVERIFY(validateForwardingConfiguration(c));
    c.mappings[1].destinationId="missing";QVERIFY(!validateForwardingConfiguration(c));
    c=sample();c.mappings[0].udpAddress=ForwardingUdpAddress{"also-present"};QVERIFY(!validateForwardingConfiguration(c));
}
void ForwardingConfigurationTest::rejectsOverlappingModbusRangesAndListenerEndpoints()
{
    auto c=sample();useModbus(c);auto&m=c.mappings[0];m.expectedPointType=LogicalPointType::Analog;m.modbusAddress->table=ForwardingModbusTable::InputRegister;m.modbusAddress->offset=10;m.modbusAddress->valueEncoding=ForwardingModbusEncoding::Float64;m.modbusAddress->registerCount=4;
    auto m2=m;m2.mappingId="mapping-2";m2.sourcePointId="point-2";m2.modbusAddress->offset=13;c.mappings.append(m2);QVERIFY(!validateForwardingConfiguration(c));c.mappings[1].modbusAddress->offset=14;QVERIFY(validateForwardingConfiguration(c));
    c.mappings[1].modbusAddress->offset=65535;QVERIFY(!validateForwardingConfiguration(c));
    c=sample();auto d=c.destinations[0];d.destinationId="dest-2";d.iec104Server->listenAddress="127.0.0.1";c.destinations.append(d);QVERIFY(!validateForwardingConfiguration(c));c.destinations[1].iec104Server->port=2405;QVERIFY(validateForwardingConfiguration(c));
}
void ForwardingConfigurationTest::doublePointRetainsRawSemanticsAndCannotInvert()
{
    auto c=sample();auto&m=c.mappings[0];m.expectedPointType=LogicalPointType::DoublePoint;m.iec104Address->typeId=31;QVERIFY(validateForwardingConfiguration(c));QVERIFY(validateForwardingSourcePoint(m,point(LogicalPointType::DoublePoint,31)));
    m.operation=ForwardingOperation::BoolInvert;QVERIFY(!validateForwardingConfiguration(c));m.operation=ForwardingOperation::Direct;useModbus(c);m.modbusAddress->table=ForwardingModbusTable::InputRegister;m.modbusAddress->valueEncoding=ForwardingModbusEncoding::UInt16;QVERIFY(validateForwardingConfiguration(c));m.modbusAddress->valueEncoding=ForwardingModbusEncoding::Boolean;QVERIFY(!validateForwardingConfiguration(c));
}
void ForwardingConfigurationTest::integerAnalogCannotPassThroughDoubleTransformation()
{
    auto c=sample();auto&m=c.mappings[0];m.expectedPointType=LogicalPointType::Analog;m.iec104Address->typeId=35;auto p=point(LogicalPointType::Analog,11);QVERIFY(validateForwardingConfiguration(c));QVERIFY(validateForwardingSourcePoint(m,p));
    m.operation=ForwardingOperation::ScaleOffset;m.scale=2;QVERIFY(!validateForwardingConfiguration(c));m.iec104Address->typeId=36;QVERIFY(validateForwardingConfiguration(c));QVERIFY(!validateForwardingSourcePoint(m,p));
    p.iec104Inputs[0].typeId=13;QVERIFY(validateForwardingSourcePoint(m,p));m.operation=ForwardingOperation::Direct;m.scale=1;m.iec104Address->typeId=35;QVERIFY(!validateForwardingSourcePoint(m,p));
    useModbus(c);m.modbusAddress->table=ForwardingModbusTable::InputRegister;m.modbusAddress->valueEncoding=ForwardingModbusEncoding::Float64;m.modbusAddress->registerCount=4;QVERIFY(validateForwardingSourcePoint(m,p));p.iec104Inputs[0].typeId=11;QVERIFY(!validateForwardingSourcePoint(m,p));
}
void ForwardingConfigurationTest::typedProtocolsAndSendPoliciesAreBoundedAndNoControl()
{
    auto c=sample();useModbus(c);c.destinations[0].modbusTcpServer->writePolicy="emitDataInput";QVERIFY(!validateForwardingConfiguration(c));
    c=sample();auto&d=c.destinations[0];d.iec104Server.reset();d.protocol=ForwardingProtocol::UdpSender;d.udpSender=ForwardingUdpSenderSettings{};d.udpSender->remoteAddress="127.0.0.1";d.udpSender->remotePort=12345;c.mappings[0].iec104Address.reset();c.mappings[0].udpAddress=ForwardingUdpAddress{"status-1"};QVERIFY(validateForwardingConfiguration(c));
    ForwardingConfiguration decoded;QVERIFY(decodeForwardingConfiguration(encodeForwardingConfiguration(c),&decoded));d.udpSender->payloadProfileId="custom-script";QVERIFY(!validateForwardingConfiguration(c));d.udpSender->payloadProfileId="powercomm.point.v1";d.sendPolicy.deadband=-1;QVERIFY(!validateForwardingConfiguration(c));d.sendPolicy.deadband=0;d.sendPolicy.intervalMs=99;QVERIFY(!validateForwardingConfiguration(c));d.sendPolicy.intervalMs=100;d.udpSender->maximumPendingBatches=4097;QVERIFY(!validateForwardingConfiguration(c));
}
void ForwardingConfigurationTest::sourceReferencesDistinguishUnassignedDisabledAndActive()
{
    auto c=sample();auto refs=forwardingSourceReferences(c);QCOMPARE(refs.size(),1);QVERIFY(refs[0].active);QCOMPARE(refs[0].nodeId,"node-1");
    c.destinations[0].enabled=false;c.destinations[0].nodeId.clear();QVERIFY(validateForwardingConfiguration(c));refs=forwardingSourceReferences(c);QVERIFY(!refs[0].active);QVERIFY(refs[0].nodeId.isEmpty());c.destinations[0].enabled=true;QVERIFY(!validateForwardingConfiguration(c));
    c=sample();auto p=point(LogicalPointType::DoublePoint,31);QVERIFY(!validateForwardingSourcePoint(c.mappings[0],p));
}
void ForwardingConfigurationTest::validatesRecordReceiptsAndStableDerivedIds()
{
    auto c=sample();auto data=encodeForwardingConfiguration(c);ForwardingConfigurationRecord r{"project-1","revision-1",1,data,QCryptographicHash::hash(data,QCryptographicHash::Sha256)};QVERIFY(validateForwardingConfigurationRecord(r));r.sha256[0]^=1;QVERIFY(!validateForwardingConfigurationRecord(r));
    const auto a=forwardingRuntimeId(u"point",u"project-1",u"dest-1",u"mapping-1");QVERIFY(isForwardingIdentifier(a));QCOMPARE(a,forwardingRuntimeId(u"point",u"project-1",u"dest-1",u"mapping-1"));QVERIFY(a!=forwardingRuntimeId(u"binding",u"project-1",u"dest-1",u"mapping-1"));QVERIFY(a!=forwardingRuntimeId(u"point",u"project-1",u"dest-1",u"mapping-2"));QVERIFY(a!=forwardingRuntimeId(u"point",u"project-2",u"dest-1",u"mapping-1"));
    ForwardingOperationRecord op{"project-1","revision-1","operation-1","actor-1",QByteArray(32,'a'),QByteArray(32,'b'),1,2,QDateTime::currentDateTimeUtc()};QVERIFY(validateForwardingOperationRecord(op));op.configurationRowVersion=0;QVERIFY(!validateForwardingOperationRecord(op));
}
void ForwardingConfigurationTest::everyObjectBudgetIncludesDisabledConfiguration()
{
    auto c=sample();c.mappings.clear();for(int i=0;i<MaximumForwardingMappingsPerDestination+1;++i){auto m=sample().mappings[0];m.mappingId=QStringLiteral("map-%1").arg(i);m.iec104Address->ioa=quint32(i+1);m.enabled=false;c.mappings.append(m);}QVERIFY(!validateForwardingConfiguration(c));c.mappings.removeLast();QVERIFY(validateForwardingConfiguration(c));
    c=sample();c.destinations.clear();c.mappings.clear();for(int i=0;i<MaximumForwardingDestinations;++i){auto d=sample().destinations[0];d.destinationId=QStringLiteral("dest-%1").arg(i);d.nodeId.clear();d.enabled=false;c.destinations.append(d);}QVERIFY(validateForwardingConfiguration(c));auto over=c;auto extra=sample().destinations[0];extra.destinationId=QStringLiteral("dest-over");extra.nodeId.clear();extra.enabled=false;over.destinations.append(extra);QVERIFY(!validateForwardingConfiguration(over));
    ForwardingConfiguration decoded;QVERIFY(!decodeForwardingConfiguration(QByteArray(MaximumForwardingConfigurationBytes+1,' '),&decoded));
}
void ForwardingConfigurationTest::ev8000ProfileRoundTripAndSafety()
{
    auto c=sample();auto &d=c.destinations[0];d.protocol=ForwardingProtocol::UdpSender;d.iec104Server.reset();d.udpSender=ForwardingUdpSenderSettings{};d.udpSender->remoteAddress="127.0.0.1";d.udpSender->remotePort=9300;d.udpSender->payloadProfileId="ev8000.point.v1";d.udpSender->stationId=0;d.udpSender->timestampZone="Asia/Shanghai";d.udpSender->missingSourceTime="sendTime";
    auto &m=c.mappings[0];m.iec104Address.reset();m.udpAddress=ForwardingUdpAddress{"point-key",quint16(0)};
    const auto data=encodeForwardingConfiguration(c);QVERIFY(!data.isEmpty());ForwardingConfiguration decoded;QVERIFY(decodeForwardingConfiguration(data,&decoded));QCOMPARE(encodeForwardingConfiguration(decoded),data);
    ForwardingConfigurationRecord record{"project-1","revision-1",1,data,{}};const auto package=ForwardingConfigurationPackageCodec::encode(record);QVERIFY(!package.isEmpty());ForwardingConfigurationRecord restored;QVERIFY(ForwardingConfigurationPackageCodec::decode(package,ProjectPackageImportMode::BackupRestore,{},&restored));QCOMPARE(restored.configurationJson,data);
    QVERIFY(ForwardingConfigurationPackageCodec::decode(package,ProjectPackageImportMode::ProjectImport,{},&restored));QVERIFY(decodeForwardingConfiguration(restored.configurationJson,&decoded));QVERIFY(!decoded.destinations[0].enabled);QVERIFY(decoded.destinations[0].nodeId.isEmpty());QVERIFY(!decoded.mappings[0].enabled);QCOMPARE(*decoded.destinations[0].udpSender->stationId,quint16(0));QCOMPARE(*decoded.mappings[0].udpAddress->monitorIndex,quint16(0));
    auto bad=c;bad.mappings[0].udpAddress->monitorIndex.reset();QVERIFY(!validateForwardingConfiguration(bad));bad=c;bad.destinations[0].udpSender->stationId.reset();QVERIFY(!validateForwardingConfiguration(bad));bad=c;bad.destinations[0].udpSender->ackMode=ForwardingUdpAckMode::Required;QVERIFY(!validateForwardingConfiguration(bad));bad=c;bad.destinations[0].qualityLossPolicy=ForwardingQualityLossPolicy::Reject;QVERIFY(!validateForwardingConfiguration(bad));bad=c;bad.mappings[0].expectedPointType=LogicalPointType::DoublePoint;QVERIFY(!validateForwardingConfiguration(bad));bad=c;bad.mappings[0].sourceKind="calculated";QVERIFY(!validateForwardingConfiguration(bad));bad=c;bad.mappings[0].udpAddress->key="ev8000:legacy-key";QVERIFY(validateForwardingConfiguration(bad));
    auto duplicate=c.mappings[0];duplicate.mappingId="mapping-2";duplicate.sourcePointId="point-2";duplicate.udpAddress->key="other";c.mappings.append(duplicate);QVERIFY(!validateForwardingConfiguration(c));
}
void ForwardingConfigurationTest::boundedRangesPreserveIdentityAndRejectCollisions()
{
    auto c=sample(); c.mappings.clear();
    c.iec104Ranges.append({"range-1","upstream-1","channel-1",1,1,200000,1,1,true});
    QString error; QVERIFY2(validateForwardingConfiguration(c,&error),qPrintable(error));
    ForwardingConfiguration decoded; const auto data=encodeForwardingConfiguration(c);
    QVERIFY(decodeForwardingConfiguration(data,&decoded)); QCOMPARE(encodeForwardingConfiguration(decoded),data);
    QCOMPARE(forwardingConfigurationToJson(c).value("schemaVersion").toInt(),2);
    QVector<ForwardingMapping> expanded; auto p=point(LogicalPointType::SinglePoint,1);
    QVERIFY(expandForwardingRangesForPoint(c,p,&expanded)); QCOMPARE(expanded.size(),1);
    const auto id=expanded[0].mappingId; QCOMPARE(expanded[0].iec104Address->ioa,quint32(1));
    p.iec104Inputs[0].ioa=200000; QVERIFY(expandForwardingRangesForPoint(c,p,&expanded));
    QCOMPARE(expanded[0].mappingId,id); QCOMPARE(expanded[0].iec104Address->ioa,quint32(200000));
    p.iec104Inputs[0].ioa=200001; QVERIFY(expandForwardingRangesForPoint(c,p,&expanded)); QVERIFY(expanded.isEmpty());
    p.iec104Inputs[0].ioa=1; p.iec104Inputs.append({"input-2","another",2,1,true});
    QVERIFY(!expandForwardingRangesForPoint(c,p,&expanded));
    auto bad=c; bad.iec104Ranges[0].lastInputIoa=200001; QVERIFY(!validateForwardingConfiguration(bad));
    bad=c; bad.iec104Ranges[0].firstOutputIoa=0xffffff; QVERIFY(!validateForwardingConfiguration(bad));
    bad=c; bad.iec104Ranges[0].outputTypeId=13; QVERIFY(!validateForwardingConfiguration(bad));
    c.iec104Ranges[0].lastInputIoa=100;
    bad=c; bad.mappings=sample().mappings; bad.mappings[0].enabled=false; QVERIFY(!validateForwardingConfiguration(bad));
    bad=c; bad.iec104Ranges.append({"range-2","upstream-1","channel-2",1,1,100,100,1,false});
    QVERIFY(!validateForwardingConfiguration(bad)); bad.iec104Ranges[1].firstOutputIoa=101; QVERIFY(validateForwardingConfiguration(bad));
    bad.iec104Ranges[1].sourceChannelId="channel-1"; QVERIFY(!validateForwardingConfiguration(bad));
    auto json=forwardingConfigurationToJson(c); json["schemaVersion"]=1; QVERIFY(!decodeForwardingConfiguration(bytes(json),&decoded));
    json=forwardingConfigurationToJson(c); json["iec104Ranges"]=QJsonArray{}; QVERIFY(decodeForwardingConfiguration(bytes(json),&decoded)); QVERIFY(decoded.iec104Ranges.isEmpty());
}
void ForwardingConfigurationTest::stagedControlMetadataRoundTripsWithoutAuthority()
{
    auto c=sample();
    control::ControlTarget t;
    t.targetId="breaker";t.pointId="point-1";t.targetBindingId="input-1";t.nodeId="node-1";t.equipmentId="device";
    t.action=control::ControlAction::Close;t.sourceGeneration="1";t.configRevision="forwarding-config-only";
    t.enabled=false;t.approvalRequired=true;t.executionMode="protocol";
    t.operation=control::ControlOperation{QStringLiteral("合闸"),{},{},{},0};
    t.protocolControl=control::ControlProtocol{"channel-1",1,51,true};
    t.protocolControl->encoding=control::ControlEncoding{45,"fixed","1","1","0"};
    c.controlPoints={t};c.controlMappings={{"upstream-1","breaker","close",21}};
    QString diagnostic;QVERIFY2(validateForwardingConfiguration(c,&diagnostic),qPrintable(diagnostic));
    const auto encoded=encodeForwardingConfiguration(c);
    ForwardingConfigurationRecord backup{"project-1","revision-1",1,encoded,QCryptographicHash::hash(encoded,QCryptographicHash::Sha256)};
    const auto archive=ForwardingConfigurationPackageCodec::encode(backup);
    QVERIFY(!archive.isEmpty());ForwardingConfigurationRecord restored;
    QVERIFY2(ForwardingConfigurationPackageCodec::decode(archive,ProjectPackageImportMode::BackupRestore,{},&restored,&diagnostic),qPrintable(diagnostic));
    QCOMPARE(restored.configurationJson,encoded);
    ForwardingConfiguration decoded;QVERIFY(decodeForwardingConfiguration(encoded,&decoded));
    QCOMPARE(decoded.controlPoints.size(),1);QCOMPARE(decoded.controlMappings.first().ioa,21u);
    QVERIFY(!decoded.controlPoints.first().enabled);QVERIFY(decoded.controlPoints.first().approvalRequired);
    auto preference=c;
    preference.acquisitionControlModes=QJsonObject{{"channel-1","direct"}};
    QVERIFY(!validateForwardingConfiguration(preference));
    preference.controlPoints[0].protocolControl->selectBeforeExecute=false;
    const auto preferred=encodeForwardingConfiguration(preference);
    QVERIFY2(decodeForwardingConfiguration(preferred,&decoded,&diagnostic),qPrintable(diagnostic));
    QCOMPARE(decoded.acquisitionControlModes,preference.acquisitionControlModes);
    QVERIFY(!decoded.controlPoints[0].protocolControl->selectBeforeExecute);
    QVERIFY(!decoded.controlPoints[0].enabled&&decoded.controlPoints[0].approvalRequired);
    auto json=forwardingConfigurationToJson(preference);
    for(const QJsonValue &badModes:{QJsonValue(QJsonArray{}),QJsonValue(QJsonObject{}),
        QJsonValue(QJsonObject{{"channel-1",true}}),QJsonValue(QJsonObject{{"bad/channel","direct"}})}){
        json["acquisitionControlModes"]=badModes;
        QVERIFY(!decodeForwardingConfiguration(bytes(json),&decoded));
    }
    auto bad=c;bad.controlPoints[0].enabled=true;QVERIFY(!validateForwardingConfiguration(bad));
    bad=c;bad.controlMappings.append(c.controlMappings[0]);QVERIFY(!validateForwardingConfiguration(bad));
    bad=c;bad.controlPoints.clear();QVERIFY(!validateForwardingConfiguration(bad));
    bad=c;bad.destinations[0].nodeId="other-node";QVERIFY(!validateForwardingConfiguration(bad));
    bad=c;bad.controlMappings[0].action="open";QVERIFY(!validateForwardingConfiguration(bad));
}
QTEST_GUILESS_MAIN(ForwardingConfigurationTest)
#include "test_forwarding_configuration.moc"
