#include <powercomm/forwardmodel/Iec61850Resources.h>
#include <powercomm/forwardmodel/RuntimeBundleModel.h>
#include <powercomm/app/model/projectmodeljsoncodec.h>
#include <powercomm/app/validation/projectvalidator.h>
#include <powercomm/iec104/iec104server.h>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QCryptographicHash>
#include <QHostAddress>
#include <QSet>
#include <algorithm>

namespace PowerComm::ForwardModel {
QString runtimeForwardingChannelId(QStringView project, QStringView destination)
{
    const auto bytes=QJsonDocument(QJsonArray{QStringLiteral("channel"), project.toString(), destination.toString(), QString{}})
        .toJson(QJsonDocument::Compact);
    return QStringLiteral("fw-channel-")+QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex().left(40));
}

std::optional<DecodedRuntimeBundle> decodeRuntimeBundleModel(
    const ForwardWire::RuntimeBundle &bundle, QString *error)
{
    using namespace ForwardWire;
    using namespace App;
    const auto fail = [&](const char *code) -> std::optional<DecodedRuntimeBundle> {
        if (error) *error = QString::fromLatin1(code);
        return std::nullopt;
    };
    if (!validateRuntimeBundle(bundle, error)) return std::nullopt;
    const auto &manifest = bundle.manifest;
    DecodedRuntimeBundle result;
    result.plan = {manifest.projectId, manifest.revisionId, manifest.nodeId, manifest.sourceRowVersion, {}};
    result.plan.schemaVersion = manifest.schemaVersion;
    QHash<QString, qsizetype> partitions, ruleIndexes;
    for (const auto &partition : manifest.partitions) {
        partitions.insert(partition.partitionId, result.plan.partitions.size());
        result.plan.partitions.append({partition.partitionId, partition.channelId, {}});
    }
    QHash<QString, QByteArray> channelBytes, groupBytes, ruleBytes;
    QHash<QString, qsizetype> outputPointsByChannel;
    QSet<QString> points, bindings, endpoints, addresses, mappingIds;
    qsizetype outputCount=0, resourceBytes=0;
    QHash<QString,QJsonObject> resources;
    for (qsizetype i = 0; i < bundle.blocks.size(); ++i) {
        const auto &descriptor = manifest.blocks[i];
        auto nativeBytes=bundle.blocks[i];
        QJsonObject resource;
        if(nativeBytes.contains("\"iec61850Resources\"")){
            auto envelope=QJsonDocument::fromJson(nativeBytes).object();
            if(envelope.take("scadaMmsAcquisitionV1")!=QJsonValue(true))return fail("RUNTIME_BUNDLE_MMS_MODEL_VERSION");
            const auto list=envelope.take("iec61850Resources").toArray();
            if(list.size()!=1 || !list.first().isObject())return fail("RUNTIME_BUNDLE_MMS_RESOURCES");
            resource=list.first().toObject();
            const auto id=resource["id"].toString();
            if(resource.size()!=4 || id.size()!=64 || resource["sha256"]!=id || resource["fileName"]!="device.scl")
                return fail("RUNTIME_BUNDLE_MMS_RESOURCES");
            if(!resources.contains(id)){
                const auto base64=resource["contentBase64"].toString().toLatin1();
                const auto xml=QByteArray::fromBase64(base64,QByteArray::AbortOnBase64DecodingErrors);
                if(xml.isEmpty() || xml.toBase64()!=base64 || QCryptographicHash::hash(xml,QCryptographicHash::Sha256).toHex()!=id.toLatin1()
                    || resources.size()>=256 || (resourceBytes+=xml.size())>32*1024*1024)
                    return fail("RUNTIME_BUNDLE_MMS_RESOURCES");
                resources.insert(id,resource);result.mmsResources.append(resource);
            } else if(resources[id]!=resource)return fail("RUNTIME_BUNDLE_MMS_RESOURCE_CONFLICT");
            nativeBytes=QJsonDocument(envelope).toJson(QJsonDocument::Compact);
            envelope["iec61850Resources"]=list;envelope["scadaMmsAcquisitionV1"]=true;
            if(QJsonDocument(envelope).toJson(QJsonDocument::Compact)!=bundle.blocks[i])return fail("RUNTIME_BUNDLE_MODEL_CANONICAL");
        }
        const auto decoded = ProjectModelJsonCodec::decode(nativeBytes);
        if (!decoded) return fail("RUNTIME_BUNDLE_MODEL_DECODE");
        const auto &model = decoded.value();
        const auto encoded = ProjectModelJsonCodec::encode(model);
        if (!encoded || encoded.value() != nativeBytes) return fail("RUNTIME_BUNDLE_MODEL_CANONICAL");
        if(i==0)result.model.channelFailurePolicy=model.channelFailurePolicy;
        if ((model.schemaVersion != 6 && model.schemaVersion != 7) || model.channels.isEmpty() || model.channels.size()>129
            || model.points.size()!=descriptor.pointCount+model.mappings.size()
            || model.bindings.size()!=model.points.size()
            || model.forwardConflictPolicy!=result.model.forwardConflictPolicy
            || model.channelFailurePolicy!=result.model.channelFailurePolicy
            || !ProjectValidator{}.validate(model).isValid())
            return fail("RUNTIME_BUNDLE_MODEL_SCOPE");
        outputCount+=model.mappings.size();
        if(outputCount>200000)return fail("RUNTIME_BUNDLE_OUTPUT_CAPACITY");
        auto &partition = result.plan.partitions[partitions.value(descriptor.partitionId)];
        QHash<QString,ChannelRole> blockChannels;
        int inputs=0;
        for(const auto &channel:model.channels) {
            if(!channel.enabled || (channel.protocol!=ProtocolKind::Iec104 && channel.protocol!=ProtocolKind::Iec61850))
                return fail("RUNTIME_BUNDLE_CHANNEL_SCOPE");
            blockChannels.insert(channel.id.value,channel.role);
            const auto *config=std::get_if<Iec104ClientConfig>(&channel.config);
            const auto *mms=std::get_if<Iec61850ClientConfig>(&channel.config);
            const auto *output=std::get_if<Iec104ServerConfig>(&channel.config);
            if(channel.role==ChannelRole::Client) {
                if((!config&&!mms) || bool(mms)!=!resource.isEmpty() || (mms && resource["id"]!=mms->scdResourceId) ||channel.id.value!=partition.channelId||++inputs!=1)
                    return fail("RUNTIME_BUNDLE_CHANNEL_SCOPE");
            } else if(channel.role!=ChannelRole::Server||!output||output->clockSynchronizationEnabled)
                return fail("RUNTIME_BUNDLE_OUTPUT_CHANNEL_SCOPE");
            ProjectModel single;
#if defined(POWERCOMM_IEC104_ALLOWED_CLIENTS_V1)
            if (output && !output->allowedClientAddresses.isEmpty()) { single.schemaVersion=7; result.model.schemaVersion=7; }
#endif
            single.channels.append(channel);
            const auto bytes=ProjectModelJsonCodec::encode(single);
            if(!bytes)return fail("RUNTIME_BUNDLE_CHANNEL_ENCODING");
            const auto existing=channelBytes.constFind(channel.id.value);
            if(existing!=channelBytes.cend()) {
                if(*existing!=bytes.value())return fail("RUNTIME_BUNDLE_CHANNEL_CONFLICT");
                continue;
            }
            if(mms){
                const QHostAddress remote(mms->remoteAddress);
                if(remote.isNull()||remote==QHostAddress::AnyIPv4||remote==QHostAddress::AnyIPv6||remote==QHostAddress::Any)return fail("RUNTIME_BUNDLE_SOURCE_ADDRESS");
                const auto key=QStringLiteral("mms/%1/%2/%3/%4").arg(remote.toString()).arg(mms->port).arg(mms->expectedIed,mms->defaultAccessPoint);
                if(endpoints.contains(key))return fail("RUNTIME_BUNDLE_DUPLICATE_SOURCE");
                endpoints.insert(key);
            }
            if(config) {
                const QHostAddress address(config->remoteAddress);
                if(address.isNull()||address==QHostAddress::Any||address==QHostAddress::AnyIPv4||address==QHostAddress::AnyIPv6)
                    return fail("RUNTIME_BUNDLE_SOURCE_ADDRESS");
                bool ipv4=false;const auto v4=address.toIPv4Address(&ipv4);
                const auto canonical=ipv4?QHostAddress(v4).toString():address.toString();
                const auto endpoint=canonical+'/'+QString::number(config->port)+'/'+QString::number(config->commonAddress);
                if(endpoints.contains(endpoint))return fail("RUNTIME_BUNDLE_DUPLICATE_SOURCE");
                endpoints.insert(endpoint);
            }
            channelBytes.insert(channel.id.value,bytes.value());result.model.channels.append(channel);
        }
        if(inputs!=1||result.model.channels.size()>RuntimePartitionLimits::Channels+128)
            return fail("RUNTIME_BUNDLE_CHANNEL_SCOPE");
        QSet<QString> blockPoints, boundPoints, inputPoints, outputPoints;
        QHash<QString,QString> pointChannels;
        for (const auto &point : model.points) {
            if (points.contains(point.id.value)) return fail("RUNTIME_BUNDLE_POINT_DUPLICATE");
            points.insert(point.id.value); blockPoints.insert(point.id.value); result.model.points.append(point);
        }
        for (const auto &binding : model.bindings) {
            const auto *address = std::get_if<Iec104Address>(&binding.address);
            const auto *mms=std::get_if<Iec61850Address>(&binding.address);
            const bool input=binding.mode==BindingMode::DataInput;
            if (!binding.enabled || (!input&&binding.mode!=BindingMode::DataOutput) || (!address && (!mms||!input||mms->access!=Iec61850Access::Observe)) || (address && address->typeId == 16)
                || !blockChannels.contains(binding.channelId.value)
                || blockChannels.value(binding.channelId.value)!=(input?ChannelRole::Client:ChannelRole::Server)
                || !blockPoints.contains(binding.pointId.value) || boundPoints.contains(binding.pointId.value)
                || bindings.contains(binding.id.value))return fail("RUNTIME_BUNDLE_BINDING_SCOPE");
            if(!input && address->typeId!=1 && address->typeId!=13 && address->typeId!=30 && address->typeId!=36)
                return fail("RUNTIME_BUNDLE_OUTPUT_TYPE");
            const auto key=mms?binding.channelId.value+'/'+mms->domain+'/'+mms->valueReference:binding.channelId.value+'/'+QString::number(address->ioa)
                +(input?'/'+QString::number(address->typeId):QString{});
            if(addresses.contains(key))return fail(input?"RUNTIME_BUNDLE_INPUT_DUPLICATE":"RUNTIME_BUNDLE_OUTPUT_DUPLICATE");
            addresses.insert(key);bindings.insert(binding.id.value);boundPoints.insert(binding.pointId.value);
            pointChannels.insert(binding.pointId.value,binding.channelId.value);
            if(input) {
                inputPoints.insert(binding.pointId.value);
                partition.points.append({binding.pointId.value,binding.id.value,binding.channelId.value});
            } else {
                if (++outputPointsByChannel[binding.channelId.value] > Iec104::Iec104Server::MaximumPointCount)
                    return fail("RUNTIME_BUNDLE_IEC104_OUTPUT_CAPACITY");
                outputPoints.insert(binding.pointId.value);
            }
            result.model.bindings.append(binding);
        }
        if(inputPoints.size()!=descriptor.pointCount)return fail("RUNTIME_BUNDLE_INPUT_COUNT");
        QHash<QString,QString> outputGroups;
        for(const auto &mapping:model.mappings) {
            if(!mapping.enabled || !inputPoints.contains(mapping.sourcePointId.value)
                ||!outputPoints.contains(mapping.targetPointId.value)||outputGroups.contains(mapping.targetPointId.value)
                ||mappingIds.contains(mapping.id.value))return fail("RUNTIME_BUNDLE_MAPPING_SCOPE");
            mappingIds.insert(mapping.id.value);outputGroups.insert(mapping.targetPointId.value,mapping.groupId.value);
            result.model.mappings.append(mapping);
        }
        for(const auto &group:model.mappingGroups) {
            ProjectModel single;single.mappingGroups.append(group);const auto bytes=ProjectModelJsonCodec::encode(single);
            if(!group.enabled||!bytes)return fail("RUNTIME_BUNDLE_GROUP_SCOPE");
            if(groupBytes.contains(group.id.value)) {
                if(groupBytes.value(group.id.value)!=bytes.value())return fail("RUNTIME_BUNDLE_GROUP_CONFLICT");
            } else {groupBytes.insert(group.id.value,bytes.value());result.model.mappingGroups.append(group);}
        }
        QSet<QString> routed;
        for(const auto &rule:model.forwardRules) {
            if(!rule.enabled||rule.sourceChannelId.value!=partition.channelId||rule.sendPolicy.durable
                ||rule.filter.pointIds.isEmpty())return fail("RUNTIME_BUNDLE_RULE_SCOPE");
            for(const auto &point:rule.filter.pointIds) {
                if(!outputPoints.contains(point.value)||routed.contains(point.value)
                    ||pointChannels.value(point.value)!=rule.targetChannelId.value
                    ||outputGroups.value(point.value)!=rule.mappingGroupId.value)return fail("RUNTIME_BUNDLE_RULE_SCOPE");
                routed.insert(point.value);
            }
            auto identity=rule;identity.filter.pointIds.clear();ProjectModel single;single.forwardRules.append(identity);
            const auto bytes=ProjectModelJsonCodec::encode(single);if(!bytes)return fail("RUNTIME_BUNDLE_RULE_SCOPE");
            if(ruleBytes.contains(rule.id.value)) {
                if(ruleBytes.value(rule.id.value)!=bytes.value())return fail("RUNTIME_BUNDLE_RULE_CONFLICT");
                result.model.forwardRules[ruleIndexes.value(rule.id.value)].filter.pointIds+=rule.filter.pointIds;
            } else {
                ruleBytes.insert(rule.id.value,bytes.value());ruleIndexes.insert(rule.id.value,result.model.forwardRules.size());
                result.model.forwardRules.append(rule);
            }
        }
        if(routed!=outputPoints||groupBytes.size()>4096||ruleBytes.size()>4096)
            return fail("RUNTIME_BUNDLE_OUTPUT_ROUTE_COVERAGE");
    }
    for (auto &partition : result.plan.partitions)
        std::sort(partition.points.begin(), partition.points.end(), [](const auto &a, const auto &b) { return a.pointId < b.pointId; });
    if (runtimePartitionPlanDigest(result.plan) != manifest.planSha256)return fail("RUNTIME_BUNDLE_PLAN_DIGEST");
    // Decode only against the verified per-node channel set; the inventory
    // remains pure data and never configures a protocol listener or endpoint.
    if (!manifest.iec104ControlInventory.isEmpty()) {
        QHash<QString,quint16> inputs, outputs;
        for (const auto &channel : result.model.channels) {
            if (const auto *settings=std::get_if<Iec104ClientConfig>(&channel.config);settings && channel.enabled && channel.role==ChannelRole::Client)
                inputs.insert(channel.id.value,settings->commonAddress);
            if (const auto *settings=std::get_if<Iec104ServerConfig>(&channel.config);settings && channel.enabled && channel.role==ChannelRole::Server)
                outputs.insert(channel.id.value,settings->commonAddress);
        }
        for (const auto &item:manifest.iec104ControlInventory.value("rows").toArray()) {
            const auto row=item.toObject();
            const auto source=row.value("channelId").toString();
            const auto target=runtimeForwardingChannelId(manifest.projectId,row.value("destinationId").toString());
            if (!inputs.contains(source)||inputs.value(source)!=row.value("downstreamCa").toInt(-1)
                ||!outputs.contains(target)||outputs.value(target)!=row.value("upstreamCa").toInt(-1))
                return fail("RUNTIME_BUNDLE_IEC104_CONTROL_CHANNEL_SCOPE");
        }
        result.iec104ControlInventory=manifest.iec104ControlInventory;
    }
    QJsonObject envelope;
    if(!result.mmsResources.isEmpty())envelope["iec61850Resources"]=result.mmsResources;
    const auto resolved=Iec61850Resources::resolve(envelope,true);
    if(!resolved)return fail("RUNTIME_BUNDLE_MMS_RESOURCE_INVALID");
    if (!ProjectValidator{}.validate(result.model).isValid()
        || !ProjectPreflightValidator{}.validate(result.model, resolved.value().resources).isValid())return fail("RUNTIME_BUNDLE_MODEL_INVALID");
    return result;
}
} // namespace PowerComm::ForwardModel
