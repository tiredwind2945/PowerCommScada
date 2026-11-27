#include "powercommscada/integration/forward/RuntimeModelBuilder.h"
#include <QCryptographicHash>
#include <QHash>
#include <QSet>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <algorithm>

#if defined(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
#include <powercomm/forwardmodel/RuntimeBundleModel.h>
#endif

namespace powercommscada::integration::forward_ {
std::optional<ValidatedRuntimeBundleInputs> FrameworkAppRuntimeModelBuilder::validatedBundleInputs(
    const PowerComm::ForwardWire::RuntimeBundle &bundle, QString *error) const
{
#if defined(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
    using namespace PowerComm::App;
    auto decoded=PowerComm::ForwardModel::decodeRuntimeBundleModel(bundle,error);
    if(!decoded)return std::nullopt;
    QHash<QString,ValueType> pointTypes;
    pointTypes.reserve(decoded->model.points.size());
    for(const auto &point:decoded->model.points)pointTypes.insert(point.id.value,point.valueType);
    ValidatedRuntimeBundleInputs inputs;
    inputs.plan=std::move(decoded->plan);
    inputs.bindings.reserve(decoded->model.bindings.size());
    for(const auto &binding:decoded->model.bindings) {
        if(binding.mode!=BindingMode::DataInput)continue;
        const auto *address=std::get_if<Iec104Address>(&binding.address);
        const auto *mms=std::get_if<Iec61850Address>(&binding.address);
        const auto point=pointTypes.constFind(binding.pointId.value);
        if((!address && !mms) || point==pointTypes.cend() || inputs.bindings.contains(binding.pointId.value)) {
            if(error)*error=QStringLiteral("RUNTIME_BUNDLE_BINDING_PROJECTION_INVALID");
            return std::nullopt;
        }
        const auto kind=(*point==ValueType::Boolean)?QStringLiteral("singlePoint")
            :(*point==ValueType::Integer)?QStringLiteral("int64"):QStringLiteral("float64");
        if(mms){
            inputs.bindings.insert(binding.pointId.value,{binding.id.value,binding.channelId.value,
                QStringLiteral("iec61850"),mms->doublePoint?QStringLiteral("doublePoint"):kind,0});
            continue;
        }
        inputs.bindings.insert(binding.pointId.value,{binding.id.value,binding.channelId.value,
            QStringLiteral("iec104"),(address->typeId==3 || address->typeId==31)
                ?QStringLiteral("doublePoint"):kind,address->typeId});
    }
    if(error)error->clear();
    return inputs;
#else
    Q_UNUSED(bundle);
    if(error)*error=QStringLiteral("RUNTIME_BUNDLE_FRAMEWORK_UNAVAILABLE");
    return std::nullopt;
#endif
}
std::optional<PowerComm::ForwardWire::RuntimePartitionPlan>
FrameworkAppRuntimeModelBuilder::validatedBundlePlan(const PowerComm::ForwardWire::RuntimeBundle &bundle, QString *error) const
{
#if defined(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
    const auto decoded=PowerComm::ForwardModel::decodeRuntimeBundleModel(bundle,error);
    return decoded?std::optional{decoded->plan}:std::nullopt;
#else
    Q_UNUSED(bundle);
    if(error)*error=QStringLiteral("RUNTIME_BUNDLE_FRAMEWORK_UNAVAILABLE");
    return std::nullopt;
#endif
}
std::optional<PowerComm::ForwardWire::RuntimeBundle> FrameworkAppRuntimeModelBuilder::buildRealtimeBundle(
    const RuntimeModelSource &source, QStringView revisionId, quint64 sourceRowVersion,
    QStringView nodeId, const PowerComm::ForwardWire::RuntimePartitionPlan *previous, QString *error,
    qsizetype pointsPerPartition, PowerComm::ForwardWire::RuntimePartitionPlan *validatedPlan) const
{
    using namespace PowerComm::ForwardWire;
    const auto fail = [&](const char *code) -> std::optional<RuntimeBundle> {
        if (error) *error = QString::fromLatin1(code);
        return std::nullopt;
    };
#if defined(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
    if (source.channels.isEmpty() || source.channels.size() > RuntimePartitionLimits::Channels
        || source.points.isEmpty() || source.points.size() > RuntimePartitionLimits::Points)
        return fail("RUNTIME_BUNDLE_SOURCE_CAPACITY");
    if (!source.calculationJson.isEmpty())
        return fail("RUNTIME_BUNDLE_REALTIME_ONLY_REQUIRED");
    QJsonObject forwarding;
    QJsonArray forwardingMappings;
    QHash<QString, QVector<qsizetype>> mappingsBySource;
    if (!source.forwardingConfigurationJson.isEmpty()) {
        if (source.forwardingConfigurationJson.size()>128*1024*1024) return fail("RUNTIME_BUNDLE_FORWARDING_CAPACITY");
        forwarding=QJsonDocument::fromJson(source.forwardingConfigurationJson).object();
        const bool legacy=forwarding.size()==4 && forwarding["schemaVersion"]==QJsonValue(1);
        // Domain v2 ranges have already been expanded into each point's
        // rangeOutputs. Keep rejecting raw, unexpanded ranges here.
        const bool expanded=forwarding.size()==5 && forwarding["schemaVersion"]==QJsonValue(2)
            && forwarding["iec104Ranges"].isArray() && forwarding["iec104Ranges"].toArray().isEmpty();
        if((!legacy && !expanded)
            ||forwarding["projectId"]!=QJsonValue(source.projectId)||!forwarding["destinations"].isArray()
            ||!forwarding["mappings"].isArray())return fail("RUNTIME_BUNDLE_FORWARDING_INVALID");
        forwardingMappings=forwarding["mappings"].toArray();
        for (qsizetype i=0; i<forwardingMappings.size(); ++i)
            mappingsBySource[forwardingMappings[i].toObject()["sourcePointId"].toString()].append(i);
        for(const auto &v:forwarding["destinations"].toArray()) {
            const auto d=v.toObject();
            if(d["enabled"].toBool()&&(d["protocol"]!=QJsonValue("iec104Server")||d["nodeId"].toString()!=nodeId))
                return fail("RUNTIME_BUNDLE_FORWARDING_SCOPE");
        }
    }
    QHash<QString, const RuntimeIec104ChannelSource *> channels;
    QHash<QString, const RuntimePointSource *> points;
    for (const auto &channel : source.channels) {
        if (channels.contains(channel.channelId) || channel.nodeId != nodeId || !channel.enabled
            || !channel.configured || !channel.acquisitionRole || (channel.protocolId != u"iec104" && channel.protocolId != u"iec61850"))
            return fail("RUNTIME_BUNDLE_CHANNEL_INVALID");
        channels.insert(channel.channelId, &channel);
    }
    QVector<RuntimePartitionInput> inputs;
    for (const auto &point : source.points) {
        if(points.contains(point.pointId))return fail("RUNTIME_BUNDLE_POINT_INVALID");
        QString bindingId,channelId;
        if(!point.mmsInput.isEmpty() && point.inputs.isEmpty()){
            bindingId=point.mmsInput["bindingId"].toString();channelId=point.mmsInput["channelId"].toString();
        } else if(point.mmsInput.isEmpty() && point.inputs.size()==1 && point.inputs.first().enabled){
            bindingId=point.inputs.first().bindingId;channelId=point.inputs.first().channelId;
        }
        if(bindingId.isEmpty()||!channels.contains(channelId))return fail("RUNTIME_BUNDLE_POINT_INVALID");
        points.insert(point.pointId,&point);
        inputs.append({point.pointId,bindingId,channelId});
    }
    auto plan = buildRuntimePartitionPlan(source.projectId, revisionId.toString(), nodeId.toString(),
                                          sourceRowVersion, std::move(inputs), previous, error, pointsPerPartition);
    if (!plan) return std::nullopt;
    RuntimeBundle bundle;
    qsizetype bundleBytes = 0;
    bundle.manifest = {plan->projectId, plan->revisionId, plan->nodeId, plan->sourceRowVersion,
                       runtimePartitionPlanDigest(*plan), {}, {}};
    bundle.manifest.schemaVersion = plan->schemaVersion;
    for (const auto &partition : plan->partitions) {
        bundle.manifest.partitions.append({partition.partitionId, partition.channelId, partition.points.size()});
        for (qsizetype start = 0; start < partition.points.size();) {
            auto end = qMin(start + RuntimePartitionLimits::ModelBlockPoints, partition.points.size());
            // Existing peers accept any positive point count per block. Retry a
            // smaller prefix when legal long names exceed the frame budget.
            while (true) {
                RuntimeModelSource block;
                block.projectId = source.projectId;
                block.isolateChannelFailures = source.isolateChannelFailures;
                block.channels.append(*channels.value(partition.channelId));
                for (qsizetype index = start; index < end; ++index)
                    block.points.append(*points.value(partition.points[index].pointId));
                if (!forwarding.isEmpty()) {
                    QSet<QString> blockIds, usedDestinations;
                    for (const auto &point:block.points) {
                        blockIds.insert(point.pointId);
                        for(const auto &output:point.rangeOutputs) if(output.enabled) usedDestinations.insert(output.destinationId);
                    }
                    QJsonArray mappings,destinations;
                    QVector<qsizetype> mappingIndexes;
                    for (const auto &id : blockIds) mappingIndexes += mappingsBySource.value(id);
                    std::sort(mappingIndexes.begin(), mappingIndexes.end());
                    for (const auto index : mappingIndexes) {
                        const auto v=forwardingMappings[index];
                        const auto m=v.toObject();
                        mappings.append(v);if(m["enabled"].toBool())usedDestinations.insert(m["destinationId"].toString());
                    }
                    for(const auto &v:forwarding["destinations"].toArray())
                        if(usedDestinations.contains(v.toObject()["destinationId"].toString()))destinations.append(v);
                    auto selected=forwarding;selected["mappings"]=mappings;selected["destinations"]=destinations;
                    block.forwardingConfigurationJson=QJsonDocument(selected).toJson(QJsonDocument::Compact);
                }
                auto generated = build(block, nodeId);
                if (!generated.valid()) {
                    if (error) *error = generated.diagnosticCode;
                    return std::nullopt;
                }
                if (generated.modelJson.size() > RuntimeBundleLimits::BlockBytes) {
                    if (end - start <= 1) return fail("RUNTIME_BUNDLE_SINGLE_POINT_TOO_LARGE");
                    end = start + (end - start) / 2;
                    continue;
                }
                if (bundle.blocks.size() >= RuntimeBundleLimits::Blocks
                    || generated.modelJson.size() > RuntimeBundleLimits::TotalBytes - bundleBytes)
                    return fail("RUNTIME_BUNDLE_CAPACITY");
                bundleBytes += generated.modelJson.size();
                bundle.manifest.blocks.append({partition.partitionId,
                    QCryptographicHash::hash(generated.modelJson, QCryptographicHash::Sha256).toHex(),
                    generated.modelJson.size(), end - start});
                bundle.blocks.append(std::move(generated.modelJson));
                start = end;
                break;
            }
        }
    }
    // The decoded result reconstructs this plan; release the construction copy
    // before decoding so large bundles do not retain both plans at once.
    plan.reset();
    auto decoded=PowerComm::ForwardModel::decodeRuntimeBundleModel(bundle, error);
    if (!decoded) return std::nullopt;
    // Return only the plan produced by the full bundle/model validation above.
    // Callers persisting these exact bytes can avoid decoding the model again.
    if(validatedPlan)*validatedPlan=std::move(decoded->plan);
    return bundle;
#else
    Q_UNUSED(source) Q_UNUSED(revisionId) Q_UNUSED(sourceRowVersion) Q_UNUSED(nodeId) Q_UNUSED(previous) Q_UNUSED(validatedPlan)
    return fail("FRAMEWORK_APP_BUILDER_UNAVAILABLE");
#endif
}
} // namespace powercommscada::integration::forward_
