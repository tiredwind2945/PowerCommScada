#include "powercommscada/integration/forward/RuntimeModelBuilder.h"
#include "powercommscada/integration/forward/ConfigPublication.h"
#include "powercommscada/integration/forward/RuntimeModelValidator.h"
#include "ForwardingModelProjection_p.h"

#include <QHash>
#include <QCryptographicHash>
#include <QHostAddress>
#include <QSet>

#include <optional>
#include <utility>

#if defined(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
#include <powercomm/app/model/projectmodel.h>
#include <powercomm/app/model/projectmodeljsoncodec.h>
#include <powercomm/app/validation/projectvalidator.h>
#include <powercomm/iec104/iec104server.h>
static_assert(PowerComm::App::ProjectModelJsonCodec::MaximumDecodedBytes >= 256 * 1024 * 1024,
              "Rebuild Framework with the 256 MiB model decoder capacity contract");
#endif

namespace powercommscada::integration::forward_ {

RuntimeModelBuildResult FrameworkAppRuntimeModelBuilder::build(
    const RuntimeModelSource &source, QStringView targetNodeId) const
{
#if defined(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
    using namespace PowerComm::App;
    if (source.channels.size() > 256 || source.points.size() > 200000)
        return {{}, QStringLiteral("MODEL_SOURCE_LIMIT_EXCEEDED")};
    ProjectModel model;
    if (source.isolateChannelFailures)
        model.channelFailurePolicy = ChannelFailurePolicy::IsolateChannel;
    QHash<QString, const RuntimeIec104ChannelSource *> channels;
    QSet<QString> pointIds;
    QSet<QString> bindingIds;
    QSet<QString> sourceAddresses;
    QSet<QString> acquiredEndpoints;
    QString assignedNode;
    qsizetype selectedChannels = 0;
    QJsonArray mmsResources;
    QSet<QString> resourceIds;
    qsizetype resourceBytes=0;
    for (const auto &sourceChannel : source.channels) {
        if (sourceChannel.channelId.isEmpty()
            || channels.contains(sourceChannel.channelId))
            return {{}, QStringLiteral("MODEL_CHANNEL_ID_INVALID")};
        channels.insert(sourceChannel.channelId, &sourceChannel);
        if (!sourceChannel.enabled) continue;
        if (sourceChannel.nodeId.isEmpty()
            || sourceChannel.nodeId == QStringLiteral("unassigned"))
            return {{}, QStringLiteral("MODEL_NODE_UNASSIGNED")};
        if (targetNodeId.isEmpty()
            && !assignedNode.isEmpty() && assignedNode != sourceChannel.nodeId)
            return {{}, QStringLiteral("MODEL_MULTIPLE_NODES_UNSUPPORTED")};
        assignedNode = sourceChannel.nodeId;
        if (sourceChannel.protocolId == QStringLiteral("iec104")
            && sourceChannel.configured) {
            const QString endpoint = QStringLiteral("%1/%2/%3")
                .arg(QHostAddress(sourceChannel.remoteAddress).toString())
                .arg(sourceChannel.port).arg(sourceChannel.commonAddress);
            if (acquiredEndpoints.contains(endpoint))
                return {{}, QStringLiteral("MODEL_DUPLICATE_ACQUISITION")};
            acquiredEndpoints.insert(endpoint);
        }
        if(sourceChannel.protocolId=="iec61850") {
            if(!sourceChannel.acquisitionRole || !sourceChannel.configured || QHostAddress(sourceChannel.remoteAddress).isNull() || !sourceChannel.port)
                return {{},"MMS_CHANNEL_UNCONFIGURED"};
            const auto endpoint=QStringLiteral("mms/%1/%2/%3/%4").arg(QHostAddress(sourceChannel.remoteAddress).toString()).arg(sourceChannel.port).arg(sourceChannel.ied,sourceChannel.accessPoint);
            if(acquiredEndpoints.contains(endpoint))return {{},"MODEL_DUPLICATE_ACQUISITION"};
            acquiredEndpoints.insert(endpoint);
            if(!targetNodeId.isEmpty()&&sourceChannel.nodeId!=targetNodeId)continue;
            const auto &xml=sourceChannel.sclXml;
            const QString sha=QString::fromLatin1(QCryptographicHash::hash(xml,QCryptographicHash::Sha256).toHex());
            if(!resourceIds.contains(sha)) {
                resourceBytes+=xml.size();
                if(xml.isEmpty()||xml.size()>2*1024*1024||resourceBytes>4*1024*1024||resourceIds.size()>=4)return {{},"MMS_RUNTIME_RESOURCE_BUDGET"};
                resourceIds.insert(sha);mmsResources.append(QJsonObject{{"id",sha},{"sha256",sha},{"fileName","device.scl"},{"contentBase64",QString::fromLatin1(xml.toBase64())}});
            }
            Iec61850ClientConfig config;config.remoteAddress=sourceChannel.remoteAddress;config.port=sourceChannel.port;
            config.expectedIed=sourceChannel.ied;config.defaultAccessPoint=sourceChannel.accessPoint;config.scdResourceId=sha;
            for(const auto &v:sourceChannel.reports) {
                const auto r=v.toObject();Iec61850Subscription sub;
                sub.id={QStringLiteral("report-%1").arg(config.subscriptions.size()+1)};
                sub.domain=r["domain"].toString();sub.reportControlReference=r["reference"].toString();config.subscriptions.append(sub);
            }
            ChannelDefinition channel;channel.id={sourceChannel.channelId};channel.name=sourceChannel.name;
            channel.protocol=ProtocolKind::Iec61850;channel.role=ChannelRole::Client;channel.config=config;
            model.channels.append(std::move(channel));++selectedChannels;continue;
        }
        if (!targetNodeId.isEmpty() && sourceChannel.nodeId != targetNodeId)
            continue;
        if (sourceChannel.protocolId != QStringLiteral("iec104")
            || !sourceChannel.acquisitionRole || !sourceChannel.configured)
            return {{}, QStringLiteral("MODEL_CHANNEL_UNSUPPORTED")};
        ChannelDefinition channel;
        channel.id = {sourceChannel.channelId};
        channel.name = sourceChannel.name;
        channel.enabled = true;
        channel.protocol = ProtocolKind::Iec104;
        channel.role = ChannelRole::Client;
        Iec104ClientConfig config;
        config.remoteAddress = sourceChannel.remoteAddress;
        config.port = sourceChannel.port;
        config.localAddress = sourceChannel.localAddress;
        config.commonAddress = sourceChannel.commonAddress;
        config.stationTimeZone = sourceChannel.stationTimeZone;
        config.autoReconnect = sourceChannel.autoReconnect;
        config.reconnectIntervalMs = sourceChannel.reconnectIntervalMs;
        config.automaticGeneralInterrogation =
            sourceChannel.automaticGeneralInterrogation;
        channel.config = config;
        model.channels.append(std::move(channel));
        ++selectedChannels;
    }

    for (const auto &sourcePoint : source.points) {
        if (sourcePoint.pointId.isEmpty() || pointIds.contains(sourcePoint.pointId))
            return {{}, QStringLiteral("MODEL_POINT_ID_INVALID")};
        pointIds.insert(sourcePoint.pointId);
        int enabledCount = 0;
        int selectedCount = 0;
        std::optional<ValueType> valueType;
        std::optional<PointKind> kind;
        if(!sourcePoint.mmsInput.isEmpty()) {
            const auto &m=sourcePoint.mmsInput;
            const auto *channel=channels.value(m["channelId"].toString(),nullptr);
            if(!channel||!channel->enabled||channel->protocolId!="iec61850"||!channel->configured)return {{},"MMS_INPUT_CHANNEL_INVALID"};
            const auto type=m["type"].toString();
            const auto expectedType=type=="single_point"?RuntimePointType::SinglePoint:type=="double_point"?RuntimePointType::DoublePoint:RuntimePointType::Analog;
            if(expectedType!=sourcePoint.type || !QStringList{"single_point","double_point","integer","analog"}.contains(type))return {{},"MMS_INPUT_TYPE_CHANGED"};
            const auto bindingId=m["bindingId"].toString(), addressKey=channel->channelId+'/'+m["key"].toString();
            if(bindingId.isEmpty()||bindingIds.contains(bindingId)||sourceAddresses.contains(addressKey))return {{},"MMS_SOURCE_DUPLICATE"};
            bindingIds.insert(bindingId);sourceAddresses.insert(addressKey);++enabledCount;
            if(targetNodeId.isEmpty()||channel->nodeId==targetNodeId) {
                kind=(type=="single_point"||type=="double_point")?PointKind::Status:PointKind::Measurement;
                valueType=type=="single_point"?ValueType::Boolean:type=="analog"?ValueType::Real:ValueType::Integer;
                PointBinding binding;binding.id={bindingId};binding.pointId={sourcePoint.pointId};binding.channelId={channel->channelId};binding.mode=BindingMode::DataInput;
                binding.address=Iec61850Address{channel->ied,channel->accessPoint,m["domain"].toString(),m["reference"].toString(),m["quality"].toString(),m["timestamp"].toString(),Iec61850Access::Observe,type=="double_point"};
                model.bindings.append(binding);++selectedCount;
            }
        }
        for (const auto &input : sourcePoint.inputs) {
            if (!input.enabled) continue;
            ++enabledCount;
            if (enabledCount > 1)
                return {{}, QStringLiteral("MODEL_POINT_MULTIPLE_WRITERS")};
            const auto *channel = channels.value(input.channelId, nullptr);
            if (!channel || !channel->enabled || !channel->acquisitionRole
                || !channel->configured || channel->protocolId != QStringLiteral("iec104"))
                return {{}, QStringLiteral("MODEL_INPUT_CHANNEL_INVALID")};
            if (input.bindingId.isEmpty() || bindingIds.contains(input.bindingId))
                return {{}, QStringLiteral("MODEL_BINDING_ID_INVALID")};
            bindingIds.insert(input.bindingId);
            const bool counter = input.typeId == 15 || input.typeId == 37;
            const auto inputKind = pointKindForIec104(input.typeId);
            const auto inputValue = valueTypeForIec104(input.typeId);
            if (!inputKind || !inputValue || input.ioa > 0xffffff || input.typeId == 16
                || (sourcePoint.type == RuntimePointType::SinglePoint
                    && (*inputKind != PointKind::Status
                        || *inputValue != ValueType::Boolean))
                || (sourcePoint.type == RuntimePointType::DoublePoint
                    && (*inputKind != PointKind::Status
                        || *inputValue != ValueType::Integer))
                || (sourcePoint.type == RuntimePointType::Analog
                    && (*inputKind != PointKind::Measurement || counter))
                || (sourcePoint.type == RuntimePointType::Counter
                    && (!counter || *inputKind != PointKind::Measurement
                        || *inputValue != ValueType::Integer))
                || sourcePoint.type == RuntimePointType::Unsupported)
                return {{}, QStringLiteral("MODEL_INPUT_TYPE_INVALID")};
            const QString address = QStringLiteral("%1/%2/%3/%4")
                .arg(input.channelId).arg(channel->commonAddress)
                .arg(input.ioa).arg(input.typeId);
            if (sourceAddresses.contains(address))
                return {{}, QStringLiteral("MODEL_INPUT_ADDRESS_CONFLICT")};
            sourceAddresses.insert(address);
            if (isIec104Cp56Type(input.typeId)
                && channel->stationTimeZone.isEmpty())
                return {{}, QStringLiteral("MODEL_INPUT_TIMEZONE_REQUIRED")};
            kind = inputKind;
            valueType = inputValue;
            PointBinding binding;
            binding.id = {input.bindingId};
            binding.pointId = {sourcePoint.pointId};
            binding.channelId = {input.channelId};
            binding.mode = BindingMode::DataInput;
            binding.address = Iec104Address{input.ioa, input.typeId};
            if (targetNodeId.isEmpty() || channel->nodeId == targetNodeId) {
                model.bindings.append(std::move(binding));
                ++selectedCount;
            }
        }
        if (selectedCount == 0) continue;
        PointDefinition point;
        point.id = {sourcePoint.pointId};
        point.name = sourcePoint.name;
        point.kind = *kind;
        point.valueType = *valueType;
        point.unit = sourcePoint.unit;
        model.points.append(std::move(point));
    }
    QJsonObject extension, evExtension;
    const auto forwardingFailure=appendForwardingProjection(source,targetNodeId,&model,&extension,&evExtension);
    if(!forwardingFailure.isEmpty())return {{},forwardingFailure};
    if(!targetNodeId.isEmpty()&&model.channels.isEmpty())return {{},QStringLiteral("MODEL_NODE_NO_ENABLED_CHANNELS")};
    const bool generatedNative=extension.isEmpty()&&evExtension.isEmpty()&&mmsResources.isEmpty();
    if(generatedNative) {
        // This model has no external envelope to canonicalize. Validate the
        // typed model before encoding rather than rebuilding the entire graph
        // from our own JSON. The Forward process still validates received bytes.
        QHash<QString,qsizetype> outputsByChannel;
        for(const auto &binding:model.bindings) {
            if(binding.enabled&&binding.mode==BindingMode::DataOutput
                && std::holds_alternative<Iec104Address>(binding.address)
                && ++outputsByChannel[binding.channelId.value]>PowerComm::Iec104::Iec104Server::MaximumPointCount)
                return {{},"MODEL_IEC104_OUTPUT_CAPACITY"};
        }
        if(!ProjectValidator{}.validate(model).isValid())return {{},"FRAMEWORK_MODEL_STATIC_INVALID"};
        if(!ProjectPreflightValidator{}.validate(model,{}).isValid())return {{},"FRAMEWORK_MODEL_RESOURCE_UNRESOLVED"};
    }
    auto encoded = ProjectModelJsonCodec::encode(model);
    if (!encoded || encoded.value().size() > ForwardConfigCodec::MaximumModelBytes)
        return {{}, QStringLiteral("MODEL_ENCODING_FAILED")};
    if(!extension.isEmpty()||!evExtension.isEmpty()||!mmsResources.isEmpty()){
        auto json=QJsonDocument::fromJson(encoded.value()).object();if(!mmsResources.isEmpty()){json["iec61850Resources"]=mmsResources;json["scadaMmsAcquisitionV1"]=true;}if(!extension.isEmpty())json["scadaDerivedInputs"]=extension;if(!evExtension.isEmpty())json["ev8000Outputs"]=evExtension;
        encoded=AppResult<QByteArray>::success(QJsonDocument(json).toJson(QJsonDocument::Compact));
    }
    if(generatedNative)return {std::move(encoded.value()),{}};
    const FrameworkAppRuntimeModelValidator validator;
    const auto validation = validator.validate(encoded.value());
    if (!validation.valid) return {{}, validation.diagnosticCode};
    return {encoded.value(), {}};
#else
    Q_UNUSED(source)
    Q_UNUSED(targetNodeId)
    return {{}, QStringLiteral("FRAMEWORK_APP_BUILDER_UNAVAILABLE")};
#endif
}

} // namespace powercommscada::integration::forward_
