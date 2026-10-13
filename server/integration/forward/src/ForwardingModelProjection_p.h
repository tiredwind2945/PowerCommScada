#pragma once

#include "powercommscada/integration/forward/RuntimeModelBuilder.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QHostAddress>
#include <cmath>

#if defined(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
#include <powercomm/app/model/projectmodel.h>

namespace powercommscada::integration::forward_ {
inline QString forwardingProjectionId(QStringView kind, QStringView project,
    QStringView destination, QStringView identity = {})
{
    const auto bytes=QJsonDocument(QJsonArray{kind.toString(),project.toString(),destination.toString(),identity.toString()}).toJson(QJsonDocument::Compact);
    return QStringLiteral("fw-%1-%2").arg(kind.toString(),QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex().left(40)));
}

// The adapter supplies the canonical domain snapshot. The Framework owns all
// protocol/configuration validation and the actual mapping/send implementation.
inline QString appendForwardingProjection(const RuntimeModelSource &source,
    QStringView targetNodeId, PowerComm::App::ProjectModel *model)
{
    using namespace PowerComm::App;
    if(source.forwardingConfigurationJson.isEmpty())return {};
    if(source.forwardingConfigurationJson.size()>2*1024*1024)return QStringLiteral("MODEL_FORWARDING_LIMIT_EXCEEDED");
    const auto document=QJsonDocument::fromJson(source.forwardingConfigurationJson);
    if(!document.isObject())return QStringLiteral("MODEL_FORWARDING_INVALID");
    const auto config=document.object();
    if(config.size()!=4||config.value("schemaVersion")!=QJsonValue(1)||config.value("projectId").toString()!=source.projectId
        ||!config.value("destinations").isArray()||!config.value("mappings").isArray())return QStringLiteral("MODEL_FORWARDING_INVALID");
    const auto destinations=config.value("destinations").toArray(),mappings=config.value("mappings").toArray();
    if(destinations.size()>128||mappings.size()>4096)return QStringLiteral("MODEL_FORWARDING_LIMIT_EXCEEDED");
    QHash<QString,const RuntimeIec104ChannelSource*> channels;
    QHash<QString,const RuntimePointSource*> points;
    QHash<QString,PointDefinition> nativePoints;
    QSet<QString> occupied;
    for(const auto &channel:source.channels){channels.insert(channel.channelId,&channel);occupied.insert(channel.channelId);}
    for(const auto &point:source.points){points.insert(point.pointId,&point);occupied.insert(point.pointId);for(const auto &input:point.inputs)occupied.insert(input.bindingId);}
    for(const auto &point:model->points)nativePoints.insert(point.id.value,point);
    const auto reserve=[&](const QString &id){if(occupied.contains(id))return false;occupied.insert(id);return true;};
    QSet<QString> destinationIds,mappingIds;
    for(const auto &value:destinations){
        if(!value.isObject())return QStringLiteral("MODEL_FORWARDING_INVALID");
        const auto destination=value.toObject();const QString id=destination.value("destinationId").toString(),node=destination.value("nodeId").toString();
        if(id.isEmpty()||destinationIds.contains(id)||!destination.value("enabled").isBool())return QStringLiteral("MODEL_FORWARDING_INVALID");
        destinationIds.insert(id);
        if(!destination.value("enabled").toBool()||(!targetNodeId.isEmpty()&&node!=targetNodeId))continue;
        const auto nativeId=forwardingProjectionId(u"channel",source.projectId,id);
        if(!reserve(nativeId))return QStringLiteral("MODEL_FORWARDING_ID_COLLISION");
        ChannelDefinition channel;channel.id={nativeId};channel.name=destination.value("name").toString();
        const auto protocol=destination.value("protocol").toString();
        const auto settings=destination.value(protocol).toObject();
        channel.qualityLossPolicy=destination.value("qualityLossPolicy").toString()==u"allowWithDiagnostic"?QualityLossPolicy::AllowWithDiagnostic:QualityLossPolicy::Reject;
        if(protocol==u"iec104Server"){
            Iec104ServerConfig s;s.listenAddress=settings.value("listenAddress").toString();s.port=quint16(settings.value("port").toInt());s.commonAddress=quint16(settings.value("commonAddress").toInt());
            s.maximumConnections=settings.value("maximumConnections").toInt();s.independentSessions=settings.value("independentSessions").toBool();s.interrogationEnabled=settings.value("interrogationEnabled").toBool();
            if(settings.value("clockSynchronizationEnabled")!=QJsonValue(false))return QStringLiteral("MODEL_FORWARD_CONTROL_DISABLED");
            s.clockSynchronizationEnabled=false;s.stationTimeZone=settings.value("stationTimeZone").toString();channel.protocol=ProtocolKind::Iec104;channel.role=ChannelRole::Server;channel.config=s;
        }else if(protocol==u"modbusTcpServer"){
            if(settings.value("writePolicy").toString()!=u"reject")return QStringLiteral("MODEL_FORWARD_CONTROL_DISABLED");
            if(channel.qualityLossPolicy==QualityLossPolicy::Reject)return QStringLiteral("MODEL_FORWARD_QUALITY_LOSS_REQUIRES_CONFIRMATION");
            ModbusTcpServerConfig s;s.listenAddress=settings.value("listenAddress").toString();s.port=quint16(settings.value("port").toInt());s.defaultUnitId=quint8(settings.value("defaultUnitId").toInt());s.maximumConnections=settings.value("maximumConnections").toInt();s.writePolicy=ModbusServerWritePolicy::Reject;
            channel.protocol=ProtocolKind::ModbusTcp;channel.role=ChannelRole::Server;channel.config=s;
        }else if(protocol==u"udpSender"){
            UdpSenderConfig s;s.remoteAddress=settings.value("remoteAddress").toString();s.remotePort=quint16(settings.value("remotePort").toInt());s.localAddress=settings.value("localAddress").toString();s.localPort=quint16(settings.value("localPort").toInt());
            s.payloadProfileId=settings.value("payloadProfileId").toString();s.maximumDatagramBytes=settings.value("maximumDatagramBytes").toInt();s.batchWindowMs=settings.value("batchWindowMs").toInt();s.maximumPointsPerBatch=settings.value("maximumPointsPerBatch").toInt();
            s.ackMode=settings.value("ackMode").toString()==u"required"?UdpAckMode::Required:UdpAckMode::None;s.ackTimeoutMs=settings.value("ackTimeoutMs").toInt();s.maximumRetries=settings.value("maximumRetries").toInt();s.maximumPendingBatches=settings.value("maximumPendingBatches").toInt();
            if(s.payloadProfileId!=u"powercomm.point.v1")return QStringLiteral("MODEL_FORWARDING_INVALID");
            channel.protocol=ProtocolKind::Udp;channel.role=ChannelRole::Sender;channel.config=s;
        }else return QStringLiteral("MODEL_FORWARD_PROTOCOL_UNSUPPORTED");
        if(channel.role==ChannelRole::Server){
            const QHostAddress listen(settings.value("listenAddress").toString());const auto port=settings.value("port").toInt();
            for(const auto &input:source.channels){
                if(!input.enabled||input.nodeId!=node||!input.configured||input.port!=port)continue;
                const QHostAddress remote(input.remoteAddress),local(input.localAddress);
                const bool any=listen==QHostAddress::AnyIPv4||listen==QHostAddress::AnyIPv6||listen==QHostAddress::Any;
                if(remote==listen||(any&&(remote.isLoopback()||(!local.isNull()&&remote==local))))return QStringLiteral("MODEL_FORWARD_ENDPOINT_LOOP");
            }
        }
        QHash<QString,int> groupIndexes,ruleIndexes;
        int count=0;
        for(const auto &entry:mappings){
            if(!entry.isObject())return QStringLiteral("MODEL_FORWARDING_INVALID");const auto mapping=entry.toObject();
            if(mapping.value("destinationId").toString()!=id||!mapping.value("enabled").toBool())continue;
            if(++count>512)return QStringLiteral("MODEL_FORWARDING_LIMIT_EXCEEDED");
            const auto mappingId=mapping.value("mappingId").toString(),sourceId=mapping.value("sourcePointId").toString();
            if(mappingId.isEmpty()||mappingIds.contains(mappingId))return QStringLiteral("MODEL_FORWARDING_INVALID");mappingIds.insert(mappingId);
            const auto *point=points.value(sourceId,nullptr);if(!point||!nativePoints.contains(sourceId))return QStringLiteral("MODEL_FORWARD_SOURCE_INVALID");
            const RuntimeIec104InputSource *selected=nullptr;
            for(const auto &input:point->inputs){if(!input.enabled)continue;if(selected)return QStringLiteral("MODEL_FORWARD_SOURCE_INVALID");selected=&input;}
            const auto *inputChannel=selected?channels.value(selected->channelId,nullptr):nullptr;
            if(!inputChannel||!inputChannel->enabled||!inputChannel->acquisitionRole||!inputChannel->configured||inputChannel->nodeId!=node)return QStringLiteral("MODEL_FORWARD_SOURCE_NODE_MISMATCH");
            // An unspecified TCP remote is not a device address. Some hosts
            // resolve connect(0.0.0.0/::) locally, bypassing a literal
            // remote==listen comparison and feeding our output into its input.
            const QHostAddress sourceRemote(inputChannel->remoteAddress);
            if(sourceRemote.isNull()||sourceRemote==QHostAddress::Any
                ||sourceRemote==QHostAddress::AnyIPv4||sourceRemote==QHostAddress::AnyIPv6)
                return QStringLiteral("MODEL_FORWARD_SOURCE_INVALID");
            PointDefinition derived=nativePoints.value(sourceId);const bool status=derived.kind==PointKind::Status;
            const QString groupIdentity=selected->channelId+QLatin1Char('/')+(status?QStringLiteral("status"):QStringLiteral("analog"));
            if(!groupIndexes.contains(groupIdentity)){
                const auto groupId=forwardingProjectionId(u"group",source.projectId,id,groupIdentity),ruleId=forwardingProjectionId(u"rule",source.projectId,id,groupIdentity);
                if(!reserve(groupId)||!reserve(ruleId))return QStringLiteral("MODEL_FORWARDING_ID_COLLISION");
                MappingGroupDefinition group;group.id={groupId};group.name=channel.name;groupIndexes.insert(groupIdentity,int(model->mappingGroups.size()));model->mappingGroups.append(group);
                ForwardRule rule;rule.id={ruleId};rule.sourceChannelId={selected->channelId};rule.targetChannelId=channel.id;rule.mappingGroupId=group.id;
                const auto policy=destination.value("sendPolicy").toObject();const auto mode=policy.value("mode").toString();
                if(policy.value("durable")!=QJsonValue(false))return QStringLiteral("MODEL_FORWARD_DURABILITY_UNSUPPORTED");
                if(mode==u"onChange")rule.sendPolicy.mode=ForwardSendMode::OnChange;else if(mode==u"everyUpdate")rule.sendPolicy.mode=ForwardSendMode::EveryUpdate;else if(mode==u"periodic")rule.sendPolicy.mode=ForwardSendMode::Periodic;else if(mode==u"changeOrPeriodic")rule.sendPolicy.mode=ForwardSendMode::ChangeOrPeriodic;else return QStringLiteral("MODEL_FORWARDING_INVALID");
                rule.sendPolicy.deadband=status?0.0:policy.value("deadband").toDouble();rule.sendPolicy.intervalMs=policy.value("intervalMs").toInt();rule.sendPolicy.durable=false;
                if(!std::isfinite(rule.sendPolicy.deadband)||rule.sendPolicy.deadband<0||rule.sendPolicy.intervalMs<100||rule.sendPolicy.intervalMs>86400000)return QStringLiteral("MODEL_FORWARDING_INVALID");
                ruleIndexes.insert(groupIdentity,int(model->forwardRules.size()));model->forwardRules.append(rule);
            }
            const auto outputPointId=forwardingProjectionId(u"point",source.projectId,id,mappingId),bindingId=forwardingProjectionId(u"binding",source.projectId,id,mappingId),nativeMappingId=forwardingProjectionId(u"mapping",source.projectId,id,mappingId);
            if(!reserve(outputPointId)||!reserve(bindingId)||!reserve(nativeMappingId))return QStringLiteral("MODEL_FORWARDING_ID_COLLISION");
            derived.id={outputPointId};derived.name=derived.name+QStringLiteral(" → ")+channel.name;
            MappingRule native;native.id={nativeMappingId};native.sourcePointId={sourceId};native.targetPointId=derived.id;native.groupId=model->mappingGroups[groupIndexes.value(groupIdentity)].id;
            const auto operation=mapping.value("operation").toString();
            if(operation==u"direct")native.operation=MappingOperation::Direct;
            else if(operation==u"boolInvert"&&derived.valueType==ValueType::Boolean)native.operation=MappingOperation::BoolInvert;
            else if(operation==u"scaleOffset"&&derived.kind==PointKind::Measurement&&derived.valueType==ValueType::Real)native.operation=MappingOperation::ScaleOffset;
            else return QStringLiteral("MODEL_FORWARD_TRANSFORM_TYPE_INVALID");
            native.scale=mapping.value("scale").toDouble();native.offset=mapping.value("offset").toDouble();if(!std::isfinite(native.scale)||!std::isfinite(native.offset))return QStringLiteral("MODEL_FORWARDING_INVALID");
            PointBinding output;output.id={bindingId};output.pointId=derived.id;output.channelId=channel.id;output.mode=BindingMode::DataOutput;
            if(protocol==u"iec104Server"){
                const auto address=mapping.value("iec104Address").toObject();const auto type=address.value("typeId").toInt(),ioa=address.value("ioa").toInt();
                // The locked external Framework version has real CP56 support
                // for 30/36. A configured 31/35 must not produce false success.
                if(type!=30&&type!=36)return QStringLiteral("MODEL_FORWARD_OUTPUT_UNSUPPORTED");
                if(ioa<1||ioa>0xffffff||(type==30&&derived.valueType!=ValueType::Boolean)||(type==36&&(derived.kind!=PointKind::Measurement||derived.valueType!=ValueType::Real)))return QStringLiteral("MODEL_FORWARD_OUTPUT_TYPE_INVALID");
                output.address=Iec104Address{quint32(ioa),quint8(type)};
            }else if(protocol==u"modbusTcpServer"){
                const auto a=mapping.value("modbusAddress").toObject();ModbusAddress address;address.unitId=quint8(a.value("unitId").toInt());address.offset=quint16(a.value("offset").toInt());address.registerCount=quint16(a.value("registerCount").toInt());
                const auto table=a.value("table").toString(),encoding=a.value("valueEncoding").toString();
                if(table==u"coil")address.table=ModbusTable::Coil;else if(table==u"discreteInput")address.table=ModbusTable::DiscreteInput;else if(table==u"inputRegister")address.table=ModbusTable::InputRegister;else if(table==u"holdingRegister")address.table=ModbusTable::HoldingRegister;else return QStringLiteral("MODEL_FORWARDING_INVALID");
                if(encoding==u"boolean")address.valueEncoding=ModbusValueEncoding::Boolean;else if(encoding==u"uint16")address.valueEncoding=ModbusValueEncoding::UInt16;else if(encoding==u"int16")address.valueEncoding=ModbusValueEncoding::Int16;else if(encoding==u"uint32")address.valueEncoding=ModbusValueEncoding::UInt32;else if(encoding==u"int32")address.valueEncoding=ModbusValueEncoding::Int32;else if(encoding==u"float64")address.valueEncoding=ModbusValueEncoding::Float64;else return QStringLiteral("MODEL_FORWARDING_INVALID");
                address.wordOrder=a.value("wordOrder").toString()==u"leastSignificantFirst"?ModbusWordOrder::LeastSignificantFirst:ModbusWordOrder::MostSignificantFirst;
                address.byteOrder=a.value("byteOrder").toString()==u"littleEndian"?ModbusByteOrder::LittleEndian:ModbusByteOrder::BigEndian;output.address=address;
            }else{const auto key=mapping.value("udpAddress").toObject().value("key").toString();if(key.isEmpty())return QStringLiteral("MODEL_FORWARDING_INVALID");output.address=UdpPointAddress{key};}
            model->points.append(derived);model->mappings.append(native);model->bindings.append(output);model->forwardRules[ruleIndexes.value(groupIdentity)].filter.pointIds.append(derived.id);
        }
        if(!count)return QStringLiteral("MODEL_FORWARD_DESTINATION_HAS_NO_ENABLED_MAPPINGS");
        model->channels.append(channel);
        if(model->channels.size()>256||model->points.size()>4096||model->bindings.size()>8192)return QStringLiteral("MODEL_FORWARDING_LIMIT_EXCEEDED");
    }
    return {};
}
} // namespace powercommscada::integration::forward_
#endif
