#include <powercomm/forwardmodel/RuntimeBundleModel.h>
#include <powercomm/app/model/projectmodeljsoncodec.h>
#include <powercomm/app/validation/projectvalidator.h>

#include <QHash>
#include <QHostAddress>
#include <QSet>
#include <algorithm>

namespace PowerComm::ForwardModel {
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
    QHash<QString, qsizetype> partitions;
    for (const auto &partition : manifest.partitions) {
        partitions.insert(partition.partitionId, result.plan.partitions.size());
        result.plan.partitions.append({partition.partitionId, partition.channelId, {}});
    }
    QHash<QString, QByteArray> channelBytes;
    QSet<QString> points, bindings, endpoints, addresses;
    for (qsizetype i = 0; i < bundle.blocks.size(); ++i) {
        const auto &descriptor = manifest.blocks[i];
        const auto decoded = ProjectModelJsonCodec::decode(bundle.blocks[i]);
        if (!decoded) return fail("RUNTIME_BUNDLE_MODEL_DECODE");
        const auto &model = decoded.value();
        const auto encoded = ProjectModelJsonCodec::encode(model);
        if (!encoded || encoded.value() != bundle.blocks[i]) return fail("RUNTIME_BUNDLE_MODEL_CANONICAL");
        if (model.schemaVersion != 6 || model.channels.size() != 1 || !model.mappings.isEmpty()
            || !model.mappingGroups.isEmpty() || !model.forwardRules.isEmpty()
            || model.points.size() != descriptor.pointCount || model.bindings.size() != model.points.size())
            return fail("RUNTIME_BUNDLE_MODEL_SCOPE");
        auto &partition = result.plan.partitions[partitions.value(descriptor.partitionId)];
        const auto &channel = model.channels.first();
        if (channel.id.value != partition.channelId || !channel.enabled
            || channel.protocol != ProtocolKind::Iec104 || channel.role != ChannelRole::Client)
            return fail("RUNTIME_BUNDLE_CHANNEL_SCOPE");
        const auto *config = std::get_if<Iec104ClientConfig>(&channel.config);
        if (!config) return fail("RUNTIME_BUNDLE_CHANNEL_SCOPE");
        ProjectModel channelModel;
        channelModel.channels.append(channel);
        const auto channelEncoded = ProjectModelJsonCodec::encode(channelModel);
        if (!channelEncoded) return fail("RUNTIME_BUNDLE_CHANNEL_ENCODING");
        const auto existing = channelBytes.constFind(channel.id.value);
        if (existing == channelBytes.cend()) {
            const QHostAddress address(config->remoteAddress);
            if (address.isNull() || address == QHostAddress::Any || address == QHostAddress::AnyIPv4
                || address == QHostAddress::AnyIPv6) return fail("RUNTIME_BUNDLE_SOURCE_ADDRESS");
            bool ipv4 = false;
            const auto v4 = address.toIPv4Address(&ipv4);
            const auto canonicalAddress = ipv4 ? QHostAddress(v4).toString() : address.toString();
            const auto endpoint = canonicalAddress + '/' + QString::number(config->port)
                + '/' + QString::number(config->commonAddress);
            if (endpoints.contains(endpoint)) return fail("RUNTIME_BUNDLE_DUPLICATE_SOURCE");
            endpoints.insert(endpoint);
            channelBytes.insert(channel.id.value, channelEncoded.value());
            result.model.channels.append(channel);
        } else if (*existing != channelEncoded.value()) return fail("RUNTIME_BUNDLE_CHANNEL_CONFLICT");
        QSet<QString> blockPoints, boundPoints;
        for (const auto &point : model.points) {
            if (points.contains(point.id.value)) return fail("RUNTIME_BUNDLE_POINT_DUPLICATE");
            points.insert(point.id.value);
            blockPoints.insert(point.id.value);
            result.model.points.append(point);
        }
        for (const auto &binding : model.bindings) {
            const auto *address = std::get_if<Iec104Address>(&binding.address);
            if (!binding.enabled || binding.mode != BindingMode::DataInput || !address || address->typeId == 16
                || binding.channelId != channel.id || !blockPoints.contains(binding.pointId.value)
                || boundPoints.contains(binding.pointId.value) || bindings.contains(binding.id.value))
                return fail("RUNTIME_BUNDLE_BINDING_SCOPE");
            const auto key = channel.id.value + '/' + QString::number(address->ioa) + '/' + QString::number(address->typeId);
            if (addresses.contains(key)) return fail("RUNTIME_BUNDLE_INPUT_DUPLICATE");
            addresses.insert(key);
            bindings.insert(binding.id.value);
            boundPoints.insert(binding.pointId.value);
            partition.points.append({binding.pointId.value, binding.id.value, binding.channelId.value});
            result.model.bindings.append(binding);
        }
    }
    for (auto &partition : result.plan.partitions)
        std::sort(partition.points.begin(), partition.points.end(), [](const auto &a, const auto &b) { return a.pointId < b.pointId; });
    if (runtimePartitionPlanDigest(result.plan) != manifest.planSha256)
        return fail("RUNTIME_BUNDLE_PLAN_DIGEST");
    if (!ProjectValidator{}.validate(result.model).isValid()
        || !ProjectPreflightValidator{}.validate(result.model, {}).isValid())
        return fail("RUNTIME_BUNDLE_MODEL_INVALID");
    return result;
}
} // namespace PowerComm::ForwardModel
