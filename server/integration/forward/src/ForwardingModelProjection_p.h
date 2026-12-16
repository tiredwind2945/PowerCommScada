#pragma once

#include "powercommscada/integration/forward/RuntimeModelBuilder.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QHostAddress>
#include <QTimeZone>
#include <cmath>
#include <algorithm>

#if defined(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
#include <powercomm/app/model/projectmodel.h>
#include <powercomm/app/protocol/iprotocolendpoint.h>
#include <powercomm/app/model/projectmodeljsoncodec.h>
#include <powercomm/forwardmodel/RuntimeBundleModel.h>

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
    QStringView targetNodeId, PowerComm::App::ProjectModel *model, QJsonObject *extension, QJsonObject *evExtension)
{
    using namespace PowerComm::App;
    if(source.forwardingConfigurationJson.isEmpty()&&source.localForwardingConfiguration.isEmpty())return {};
    if(!source.forwardingConfigurationJson.isEmpty()&&!source.localForwardingConfiguration.isEmpty())
        return QStringLiteral("MODEL_FORWARDING_INVALID");
    if(source.forwardingConfigurationJson.size()>128*1024*1024)return QStringLiteral("MODEL_FORWARDING_LIMIT_EXCEEDED");
    const auto config=source.localForwardingConfiguration.isEmpty()
        ? QJsonDocument::fromJson(source.forwardingConfigurationJson).object()
        : source.localForwardingConfiguration;
    const auto schema=config.value("schemaVersion").toInt();
    if((schema!=1&&schema!=2)||(schema==2?config.size()!=5:config.size()!=4)
        ||schema==2&&!config.value("iec104Ranges").isArray()
        ||config.value("projectId").toString()!=source.projectId
        ||!config.value("destinations").isArray()||!config.value("mappings").isArray())return QStringLiteral("MODEL_FORWARDING_INVALID");
    const auto destinations=config.value("destinations").toArray();
    auto mappings=config.value("mappings").toArray();
    for (const auto &point : source.points) for (const auto &output : point.rangeOutputs)
        mappings.append(QJsonObject{{"mappingId",output.mappingId},{"destinationId",output.destinationId},
            {"sourcePointId",point.pointId},{"sourceKind","acquired"},{"enabled",output.enabled},
            {"operation","direct"},{"scale",1.0},{"offset",0.0},
            {"iec104Address",QJsonObject{{"ioa",int(output.ioa)},{"typeId",int(output.typeId)}}}});
    // Keep in step with project::MaximumForwardingMappings and the per-target
    // budget. The forward integration module intentionally stays independent of
    // the project layer, so the numeric budgets are mirrored here.
    if(destinations.size()>100||mappings.size()>200000)return QStringLiteral("MODEL_FORWARDING_LIMIT_EXCEEDED");
    QHash<QString,QJsonObject> calculationDefinitions;
    if(!source.calculationJson.isEmpty()){
        if(source.calculationJson.size()>2*1024*1024)return QStringLiteral("MODEL_CALCULATION_INVALID");
        const auto c=QJsonDocument::fromJson(source.calculationJson).object();
        if(c["schemaVersion"]!=QJsonValue(1)||c["projectId"]!=QJsonValue(source.projectId)||!c["definitions"].isArray()||c["definitions"].toArray().size()>4096)return QStringLiteral("MODEL_CALCULATION_INVALID");
        for(const auto &v:c["definitions"].toArray()){
            const auto d=v.toObject();const auto id=d["pointId"].toString();
            if(id.isEmpty()||calculationDefinitions.contains(id))return QStringLiteral("MODEL_CALCULATION_INVALID");
            calculationDefinitions.insert(id,d);
        }
    }
    QHash<QString,QJsonObject> externalRoutes;
    QHash<QString,const RuntimeIec104ChannelSource*> channels;
    QHash<QString,const RuntimePointSource*> points;
    QHash<QString,PointDefinition> nativePoints;
    QSet<QString> occupied;
    for(const auto &channel:source.channels){channels.insert(channel.channelId,&channel);occupied.insert(channel.channelId);}
    for(const auto &point:source.points){points.insert(point.pointId,&point);occupied.insert(point.pointId);for(const auto &input:point.inputs)occupied.insert(input.bindingId);}
    for(const auto &point:model->points)nativePoints.insert(point.id.value,point);
    const auto reserve=[&](const QString &id){if(occupied.contains(id))return false;occupied.insert(id);return true;};
    QSet<QString> destinationIds,mappingIds;
    QJsonArray evChannels;
    for(const auto &value:destinations){
        if(!value.isObject())return QStringLiteral("MODEL_FORWARDING_INVALID");
        const auto destination=value.toObject();const QString id=destination.value("destinationId").toString(),node=destination.value("nodeId").toString();
        if(id.isEmpty()||destinationIds.contains(id)||!destination.value("enabled").isBool())return QStringLiteral("MODEL_FORWARDING_INVALID");
        destinationIds.insert(id);
        if(!destination.value("enabled").toBool()||(!targetNodeId.isEmpty()&&node!=targetNodeId))continue;
        const auto nativeId=PowerComm::ForwardModel::runtimeForwardingChannelId(source.projectId,id);
        if(!reserve(nativeId))return QStringLiteral("MODEL_FORWARDING_ID_COLLISION");
        ChannelDefinition channel;channel.id={nativeId};channel.name=destination.value("name").toString();
        const auto protocol=destination.value("protocol").toString();
        const auto settings=destination.value(protocol).toObject();
        const bool ev=protocol==u"udpSender"&&settings.value("payloadProfileId")==QJsonValue("ev8000.point.v1");
        QJsonArray evMappings;
        channel.qualityLossPolicy=destination.value("qualityLossPolicy").toString()==u"allowWithDiagnostic"?QualityLossPolicy::AllowWithDiagnostic:QualityLossPolicy::Reject;
        if(protocol==u"iec104Server"){
            Iec104ServerConfig s;s.listenAddress=settings.value("listenAddress").toString();s.port=quint16(settings.value("port").toInt());s.commonAddress=quint16(settings.value("commonAddress").toInt());
            s.maximumConnections=settings.value("maximumConnections").toInt();s.independentSessions=settings.value("independentSessions").toBool();s.interrogationEnabled=settings.value("interrogationEnabled").toBool();
            if(settings.contains("allowedClientAddresses")){
#if defined(POWERCOMM_IEC104_ALLOWED_CLIENTS_V1)
                const auto list=settings.value("allowedClientAddresses");if(!list.isArray()||list.toArray().isEmpty()||list.toArray().size()>64)return QStringLiteral("MODEL_FORWARDING_INVALID");for(const auto&value:list.toArray()){if(!value.isString())return QStringLiteral("MODEL_FORWARDING_INVALID");s.allowedClientAddresses.append(value.toString());}
                model->schemaVersion=7;
#else
                return QStringLiteral("MODEL_FORWARD_ALLOWED_CLIENTS_UNSUPPORTED");
#endif
            }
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
            if(ev){
                if(!settings.value("stationId").isDouble()||settings.value("stationId").toInt(-1)<0||settings.value("stationId").toInt(-1)>65535||!QTimeZone::isTimeZoneIdAvailable(settings.value("timestampZone").toString().toUtf8())||(settings.value("missingSourceTime")!=QJsonValue("reject")&&settings.value("missingSourceTime")!=QJsonValue("sendTime"))||s.ackMode!=UdpAckMode::None||channel.qualityLossPolicy!=QualityLossPolicy::AllowWithDiagnostic)return QStringLiteral("MODEL_FORWARDING_INVALID");
            }else if(s.payloadProfileId!=u"powercomm.point.v1")return QStringLiteral("MODEL_FORWARDING_INVALID");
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
            if(++count>200000)return QStringLiteral("MODEL_FORWARDING_LIMIT_EXCEEDED");
            const auto mappingId=mapping.value("mappingId").toString(),sourceId=mapping.value("sourcePointId").toString();
            if(mappingId.isEmpty()||mappingIds.contains(mappingId))return QStringLiteral("MODEL_FORWARDING_INVALID");mappingIds.insert(mappingId);
            const auto *point=points.value(sourceId,nullptr);if(!point)return QStringLiteral("MODEL_FORWARD_SOURCE_INVALID");
            const bool calculated=mapping.value("sourceKind")==QJsonValue("calculated");
            if(mapping.contains("sourceKind")&&!calculated&&mapping.value("sourceKind")!=QJsonValue("acquired"))return QStringLiteral("MODEL_FORWARD_SOURCE_INVALID");
            const RuntimeIec104InputSource *selected=nullptr;
            QString sourceChannelId;
            if(calculated){
                const auto definition=calculationDefinitions.value(sourceId);const auto type=definition["valueType"].toString();
                if(definition.isEmpty()||!point->inputs.isEmpty()||!point->mmsInput.isEmpty()||definition["unit"].toString()!=point->unit
                    ||(type==u"boolean"?point->type!=RuntimePointType::SinglePoint:(type!=u"int64"&&type!=u"float64")||point->type!=RuntimePointType::Analog))return QStringLiteral("MODEL_FORWARD_CALCULATION_INVALID");
                if(!nativePoints.contains(sourceId)){
                    PointDefinition p;p.id={sourceId};p.name=point->name;p.unit=point->unit;p.kind=type==u"boolean"?PointKind::Status:PointKind::Measurement;p.valueType=type==u"boolean"?ValueType::Boolean:type==u"int64"?ValueType::Integer:ValueType::Real;
                    model->points.append(p);nativePoints.insert(sourceId,p);
                }
            }else{
                if(!nativePoints.contains(sourceId))return QStringLiteral("MODEL_FORWARD_SOURCE_INVALID");
                for(const auto &input:point->inputs){if(!input.enabled)continue;if(selected)return QStringLiteral("MODEL_FORWARD_SOURCE_INVALID");selected=&input;}
                if(selected && !point->mmsInput.isEmpty())return QStringLiteral("MODEL_FORWARD_SOURCE_INVALID");
                sourceChannelId=selected?selected->channelId:point->mmsInput.value("channelId").toString();
                const auto *inputChannel=channels.value(sourceChannelId,nullptr);
                if(!inputChannel||!inputChannel->enabled||!inputChannel->acquisitionRole||!inputChannel->configured||inputChannel->nodeId!=node)return QStringLiteral("MODEL_FORWARD_SOURCE_NODE_MISMATCH");
                const QHostAddress sourceRemote(inputChannel->remoteAddress);
                if(sourceRemote.isNull()||sourceRemote==QHostAddress::Any||sourceRemote==QHostAddress::AnyIPv4||sourceRemote==QHostAddress::AnyIPv6)return QStringLiteral("MODEL_FORWARD_SOURCE_INVALID");
            }
            PointDefinition derived=nativePoints.value(sourceId);const bool status=derived.kind==PointKind::Status;
            if(ev&&(calculated||mapping.value("operation")!=QJsonValue("direct")||(status&&derived.valueType!=ValueType::Boolean)))return QStringLiteral("MODEL_FORWARD_OUTPUT_TYPE_INVALID");
            const QString groupIdentity=(calculated?QStringLiteral("calculated/")+sourceId:sourceChannelId)+QLatin1Char('/')+(status?QStringLiteral("status"):QStringLiteral("analog"));
            if(!groupIndexes.contains(groupIdentity)){
                const auto groupId=forwardingProjectionId(u"group",source.projectId,id,groupIdentity),ruleId=forwardingProjectionId(u"rule",source.projectId,id,groupIdentity);
                if(!reserve(groupId)||!reserve(ruleId))return QStringLiteral("MODEL_FORWARDING_ID_COLLISION");
                MappingGroupDefinition group;group.id={groupId};group.name=channel.name;groupIndexes.insert(groupIdentity,int(model->mappingGroups.size()));model->mappingGroups.append(group);
                ForwardRule rule;rule.id={ruleId};rule.sourceChannelId={sourceChannelId};rule.targetChannelId=channel.id;rule.mappingGroupId=group.id;
                const auto policy=destination.value("sendPolicy").toObject();const auto mode=policy.value("mode").toString();
                if(policy.value("durable")!=QJsonValue(false))return QStringLiteral("MODEL_FORWARD_DURABILITY_UNSUPPORTED");
                if(mode==u"onChange")rule.sendPolicy.mode=ForwardSendMode::OnChange;else if(mode==u"everyUpdate")rule.sendPolicy.mode=ForwardSendMode::EveryUpdate;else if(mode==u"periodic")rule.sendPolicy.mode=ForwardSendMode::Periodic;else if(mode==u"changeOrPeriodic")rule.sendPolicy.mode=ForwardSendMode::ChangeOrPeriodic;else return QStringLiteral("MODEL_FORWARDING_INVALID");
                rule.sendPolicy.deadband=status?0.0:policy.value("deadband").toDouble();rule.sendPolicy.intervalMs=policy.value("intervalMs").toInt();rule.sendPolicy.durable=false;
                if(!std::isfinite(rule.sendPolicy.deadband)||rule.sendPolicy.deadband<0||rule.sendPolicy.intervalMs<100||rule.sendPolicy.intervalMs>86400000)return QStringLiteral("MODEL_FORWARDING_INVALID");
                if(calculated){
                    const auto routeId=forwardingProjectionId(u"external",source.projectId,{},sourceId);
                    auto route=externalRoutes.value(sourceId,QJsonObject{{"routeId",routeId},{"pointId",sourceId},{"definitionSha256",QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(calculationDefinitions.value(sourceId)).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex())},{"outputs",QJsonArray{}}});
                    ProjectModel rulesOnly;rulesOnly.forwardRules.append(rule);const auto bytes=ProjectModelJsonCodec::encode(rulesOnly);if(!bytes)return QStringLiteral("MODEL_ENCODING_FAILED");
                    auto outputs=route["outputs"].toArray();ruleIndexes.insert(groupIdentity,outputs.size());outputs.append(QJsonDocument::fromJson(bytes.value()).object()["forwardRules"].toArray().first());route["outputs"]=outputs;externalRoutes.insert(sourceId,route);
                }else{ruleIndexes.insert(groupIdentity,int(model->forwardRules.size()));model->forwardRules.append(rule);}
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
                const bool dp=type==3||type==31, scaled=type==11||type==35, counter=type==15||type==37;
                const bool extended=dp||scaled||counter;
#ifndef POWERCOMM_APP_IEC104_TYPED_MONITORING_V1
                if(extended)return QStringLiteral("MODEL_FORWARD_TYPED_IEC104_SDK_REQUIRED");
#endif
                if(!extended&&type!=1&&type!=13&&type!=30&&type!=36)return QStringLiteral("MODEL_FORWARD_OUTPUT_UNSUPPORTED");
                if(ioa<1||ioa>0xffffff
                    ||((type==1||type==30)&&(point->type!=RuntimePointType::SinglePoint||derived.valueType!=ValueType::Boolean))
                    ||((type==13||type==36)&&(point->type!=RuntimePointType::Analog||derived.valueType!=ValueType::Real))
                    ||(dp&&(point->type!=RuntimePointType::DoublePoint||derived.valueType!=ValueType::Integer))
                    ||(scaled&&(point->type!=RuntimePointType::Analog||derived.valueType!=ValueType::Integer||!selected
                        ||(selected->typeId!=11&&selected->typeId!=12&&selected->typeId!=35)))
                    ||(counter&&(point->type!=RuntimePointType::Counter||derived.valueType!=ValueType::Integer||!selected
                        ||(selected->typeId!=15&&selected->typeId!=37))))return QStringLiteral("MODEL_FORWARD_OUTPUT_TYPE_INVALID");
                if((type==31||type==35||type==37)&&(!selected||selected->typeId!=type))
                    return QStringLiteral("MODEL_FORWARD_OUTPUT_SOURCE_TIME_REQUIRED");
                output.address=Iec104Address{quint32(ioa),quint8(type)};
            }else if(protocol==u"modbusTcpServer"){
                const auto a=mapping.value("modbusAddress").toObject();ModbusAddress address;address.unitId=quint8(a.value("unitId").toInt());address.offset=quint16(a.value("offset").toInt());address.registerCount=quint16(a.value("registerCount").toInt());
                const auto table=a.value("table").toString(),encoding=a.value("valueEncoding").toString();
                if(table==u"coil")address.table=ModbusTable::Coil;else if(table==u"discreteInput")address.table=ModbusTable::DiscreteInput;else if(table==u"inputRegister")address.table=ModbusTable::InputRegister;else if(table==u"holdingRegister")address.table=ModbusTable::HoldingRegister;else return QStringLiteral("MODEL_FORWARDING_INVALID");
                if(encoding==u"boolean")address.valueEncoding=ModbusValueEncoding::Boolean;else if(encoding==u"uint16")address.valueEncoding=ModbusValueEncoding::UInt16;else if(encoding==u"int16")address.valueEncoding=ModbusValueEncoding::Int16;else if(encoding==u"uint32")address.valueEncoding=ModbusValueEncoding::UInt32;else if(encoding==u"int32")address.valueEncoding=ModbusValueEncoding::Int32;else if(encoding==u"float64")address.valueEncoding=ModbusValueEncoding::Float64;else return QStringLiteral("MODEL_FORWARDING_INVALID");
                address.wordOrder=a.value("wordOrder").toString()==u"leastSignificantFirst"?ModbusWordOrder::LeastSignificantFirst:ModbusWordOrder::MostSignificantFirst;
                address.byteOrder=a.value("byteOrder").toString()==u"littleEndian"?ModbusByteOrder::LittleEndian:ModbusByteOrder::BigEndian;output.address=address;
            }else{const auto address=mapping.value("udpAddress").toObject();const auto key=address.value("key").toString();if(key.isEmpty())return QStringLiteral("MODEL_FORWARDING_INVALID");output.address=UdpPointAddress{key};if(ev){const auto index=address.value("monitorIndex");if(!index.isDouble()||index.toInt(-1)<0||index.toInt(-1)>65535)return QStringLiteral("MODEL_FORWARDING_INVALID");evMappings.append(QJsonObject{{"bindingId",bindingId},{"monitorIndex",index}});}}
            model->points.append(derived);model->mappings.append(native);model->bindings.append(output);if(calculated){auto route=externalRoutes.value(sourceId);auto outputs=route["outputs"].toArray();auto rule=outputs[ruleIndexes.value(groupIdentity)].toObject();auto filter=rule["filter"].toObject();auto ids=filter["pointIds"].toArray();ids.append(derived.id.value);filter["pointIds"]=ids;rule["filter"]=filter;outputs[ruleIndexes.value(groupIdentity)]=rule;route["outputs"]=outputs;externalRoutes.insert(sourceId,route);}else model->forwardRules[ruleIndexes.value(groupIdentity)].filter.pointIds.append(derived.id);
        }
        if(!count)return QStringLiteral("MODEL_FORWARD_DESTINATION_HAS_NO_ENABLED_MAPPINGS");
        model->channels.append(channel);
        if(ev)evChannels.append(QJsonObject{{"channelId",nativeId},{"profile","ev8000.point.v1"},{"stationId",settings.value("stationId")},{"timestampZone",settings.value("timestampZone")},{"missingSourceTime",settings.value("missingSourceTime")},{"mappings",evMappings}});
        if(model->channels.size()>256||model->points.size()>400000||model->bindings.size()>400000)return QStringLiteral("MODEL_FORWARDING_LIMIT_EXCEEDED");
    }
    if(!externalRoutes.isEmpty()){
        QJsonArray routes;auto keys=externalRoutes.keys();std::sort(keys.begin(),keys.end());int outputs=0;
        for(const auto &key:keys){routes.append(externalRoutes.value(key));outputs+=externalRoutes.value(key)["outputs"].toArray().size();}
        if(routes.size()>128||outputs>128)return QStringLiteral("MODEL_DERIVED_LIMIT_EXCEEDED");
        *extension={{"schemaVersion",1},{"routes",routes}};
    }
    if(!evChannels.isEmpty())*evExtension={{"schemaVersion",1},{"channels",evChannels}};
    return {};
}
} // namespace powercommscada::integration::forward_
#endif
