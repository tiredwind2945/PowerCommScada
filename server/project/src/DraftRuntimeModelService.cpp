#include "powercommscada/project/DraftRuntimeModelService.h"

#include <utility>

namespace powercommscada::project {
namespace {

persistence::DbError failure(persistence::DbErrorCode code, QString message,
                             QString diagnostic)
{
    return {code, std::move(message), std::move(diagnostic), false};
}

integration::forward_::RuntimePointType runtimeType(LogicalPointType type)
{
    using Type = integration::forward_::RuntimePointType;
    switch (type) {
    case LogicalPointType::SinglePoint: return Type::SinglePoint;
    case LogicalPointType::DoublePoint: return Type::DoublePoint;
    case LogicalPointType::Analog: return Type::Analog;
    default: return Type::Unsupported;
    }
}

} // namespace

persistence::DbResult<ProjectRevision> DraftRuntimeModelService::generate(
    QStringView revisionId, quint64 expectedRevisionRowVersion)
{
    using Result = persistence::DbResult<ProjectRevision>;
    if (revisionId.isEmpty() || expectedRevisionRowVersion == 0)
        return Result::failure(failure(persistence::DbErrorCode::InvalidData,
            QStringLiteral("草稿修订或预期版本无效"),
            QStringLiteral("MODEL_SOURCE_REQUEST_INVALID")));
    const auto loaded = m_revisions.loadDraftRuntimeModelSource(revisionId);
    if (!loaded) return Result::failure(loaded.error());
    const auto &snapshot = loaded.value();
    if (snapshot.revision.rowVersion != expectedRevisionRowVersion
        || snapshot.revision.status != ProjectRevisionStatus::Draft)
        return Result::failure(failure(persistence::DbErrorCode::Conflict,
            QStringLiteral("草稿修订已变化或不可编辑"),
            QStringLiteral("MODEL_SOURCE_REVISION_CONFLICT")));
    integration::forward_::RuntimeModelSource source;
    source.channels.reserve(snapshot.channels.size());
    source.points.reserve(snapshot.points.size());
    for (const auto &channel : snapshot.channels) {
        integration::forward_::RuntimeIec104ChannelSource item;
        item.channelId = channel.channelId;
        item.nodeId = channel.nodeId;
        item.name = channel.channelId;
        item.protocolId = channel.protocolId;
        item.acquisitionRole = channel.role != ChannelRole::Forward;
        item.enabled = channel.enabled;
        if (channel.iec104Client) {
            const auto &config = *channel.iec104Client;
            item.configured = true;
            item.remoteAddress = config.remoteAddress;
            item.port = config.port;
            item.localAddress = config.localAddress;
            item.commonAddress = config.commonAddress;
            item.stationTimeZone = config.stationTimeZone;
            item.autoReconnect = config.autoReconnect;
            item.reconnectIntervalMs = config.reconnectIntervalMs;
            item.automaticGeneralInterrogation =
                config.automaticGeneralInterrogation;
        }
        source.channels.append(std::move(item));
    }
    for (const auto &point : snapshot.points) {
        integration::forward_::RuntimePointSource item;
        item.pointId = point.pointId;
        item.name = point.name;
        item.unit = point.unit;
        item.type = runtimeType(point.type);
        for (const auto &binding : point.iec104Inputs)
            item.inputs.append({binding.bindingId, binding.channelId,
                                binding.ioa, binding.typeId, binding.enabled});
        source.points.append(std::move(item));
    }
    const auto built = m_builder.build(source);
    if (!built.valid())
        return Result::failure(failure(
            built.diagnosticCode == QStringLiteral("FRAMEWORK_APP_BUILDER_UNAVAILABLE")
                ? persistence::DbErrorCode::Unavailable
                : persistence::DbErrorCode::InvalidData,
            QStringLiteral("草稿无法生成有效的 Forward 运行模型"),
            built.diagnosticCode));
    return m_revisions.saveDraftForwardRuntimeModel(
        revisionId, expectedRevisionRowVersion, built.modelJson);
}

} // namespace powercommscada::project
