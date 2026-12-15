#include "powercommscada/project/SclAcquisition.h"
#include "powercommscada/project/EngineeringSetup.h"
#include "powercommscada/project/DraftRuntimeModelService.h"

#include <QCryptographicHash>
#include <QRegularExpression>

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
    case LogicalPointType::Counter: return Type::Counter;
    default: return Type::Unsupported;
    }
}

integration::forward_::RuntimeModelSource toRuntimeSource(
    const DraftRuntimeModelSource &snapshot)
{
    integration::forward_::RuntimeModelSource source;
    source.projectId = snapshot.revision.projectId;
    if (snapshot.forwarding) {
        auto config = *snapshot.forwarding;
        config.iec104Ranges.clear();
        // These are engineering-only records. Keep the strict existing runtime
        // schema, and never convey command addressing in a node artifact.
        config.controlPoints.clear();
        config.controlMappings.clear();
        source.forwardingConfigurationJson = encodeForwardingConfiguration(config);
    }
    if(snapshot.calculations)source.calculationJson=encodeCalculationConfiguration(*snapshot.calculations);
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
    QSet<QString> matchedRanges;
    for (const auto &point : snapshot.points) {
        integration::forward_::RuntimePointSource item;
        item.pointId = point.pointId;
        item.name = point.name;
        item.unit = point.unit;
        item.type = runtimeType(point.type);
        for (const auto &binding : point.iec104Inputs)
            item.inputs.append({binding.bindingId, binding.channelId,
                                binding.ioa, binding.typeId, binding.enabled});
        if (snapshot.forwarding) {
            for(const auto &r:snapshot.forwarding->iec104Ranges)
                for(const auto &input:point.iec104Inputs)
                    if(input.enabled&&input.channelId==r.sourceChannelId&&input.typeId==r.sourceTypeId&&input.ioa>=r.firstInputIoa&&input.ioa<=r.lastInputIoa)matchedRanges.insert(r.rangeId);
            QVector<ForwardingMapping> expanded;
            if (!expandForwardingRangesForPoint(*snapshot.forwarding, point, &expanded)) {
                // Fail closed in the builder; never silently omit a bad mapping.
                source.forwardingConfigurationJson = QByteArrayLiteral("invalid range source");
            } else for (const auto &mapping : expanded)
                item.rangeOutputs.append({mapping.mappingId, mapping.destinationId,
                    mapping.iec104Address->ioa, mapping.iec104Address->typeId, mapping.enabled});
        }
        source.points.append(std::move(item));
    }
    if(snapshot.forwarding)for(const auto &r:snapshot.forwarding->iec104Ranges)
        if(r.enabled&&!matchedRanges.contains(r.rangeId))for(const auto &d:snapshot.forwarding->destinations)
            if(d.destinationId==r.destinationId&&d.enabled)source.forwardingConfigurationJson=QByteArrayLiteral("empty active range");
    applyMmsEngineeringSource(source,snapshot.mmsEngineeringSetup,snapshot.mmsPointOrigins);
    return source;
}

persistence::DbError modelFailure(QString diagnostic)
{
    return failure(
        diagnostic == QStringLiteral("FRAMEWORK_APP_BUILDER_UNAVAILABLE")
            ? persistence::DbErrorCode::Unavailable
            : persistence::DbErrorCode::InvalidData,
        QStringLiteral("草稿无法生成有效的 Forward 运行模型"),
        std::move(diagnostic));
}

} // namespace

void applyMmsEngineeringSource(integration::forward_::RuntimeModelSource &source,
                               const QJsonObject &setup,const QJsonObject &storedOrigins) {
    QHash<QString,QJsonObject> mmsSources,mmsInputs;
    const auto generated=setup["generated"].toObject();
    const auto origins=storedOrigins.isEmpty()?generated["origins"].toObject():storedOrigins;
    QMap<QPair<QString,QString>,QString> identities;
    for(auto it=origins.begin();it!=origins.end();++it) {
        const auto origin=it.value().toObject();
        if(origin.contains("mmsType"))identities.insert({origin["channelId"].toString(),origin["sourcePointKey"].toString()},it.key());
    }
    for(const auto &v:setup["sources"].toArray()) {
        const auto row=v.toObject();
        if(row.contains("mms"))mmsSources.insert(row["channelId"].toString(),row);
    }
    for (auto &item:source.channels) {
        if(item.enabled && item.protocolId=="iec61850" && mmsSources.contains(item.channelId)) {
            const auto row=mmsSources.value(item.channelId), options=row["mms"].toObject();
            const auto selection=selectSclPoints(row,setup["sclOriginals"].toObject());
            item.ied=options["ied"].toString();item.accessPoint=options["accessPoint"].toString();
            item.remoteAddress=row["remoteAddress"].toString();item.port=quint16(row["port"].toInt());
            item.sclXml=selection.runtimeXml;item.reports=selection.reports;
            item.configured=selection.error.isEmpty()&& !item.sclXml.isEmpty()
                && (row["nodeId"].toString().isEmpty() || row["nodeId"]==item.nodeId)
                && generated["inputSha256"].toString().toLatin1()==engineeringDigest(engineeringEditableSetup(setup));
            for(const auto &v:selection.points) {
                auto point=v.toObject();
                const auto key=item.ied+"/"+item.accessPoint+"/"+point["key"].toString();
                const auto id=identities.value({item.channelId,key});
                if(id.isEmpty()||mmsInputs.contains(id)){item.configured=false;break;}
                point["channelId"]=item.channelId;point["bindingId"]=sclBindingId(id);mmsInputs.insert(id,point);
            }
            source.isolateChannelFailures=true;
        }
    }
    for(auto &point:source.points) point.mmsInput=mmsInputs.take(point.pointId);
    if(!mmsInputs.isEmpty())for(auto &channel:source.channels)if(channel.protocolId=="iec61850")channel.configured=false;
}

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
    const auto built = m_builder.build(toRuntimeSource(snapshot));
    if (!built.valid())
        return Result::failure(modelFailure(built.diagnosticCode));
    return m_revisions.saveDraftForwardRuntimeModel(
        revisionId, expectedRevisionRowVersion, built.modelJson);
}

persistence::DbResult<NodeDraftRuntimeModel> DraftRuntimeModelService::buildForNode(
    QStringView revisionId, quint64 expectedRevisionRowVersion,
    QStringView nodeId)
{
    using Result = persistence::DbResult<NodeDraftRuntimeModel>;
    static const QRegularExpression idPattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    if (revisionId.isEmpty() || expectedRevisionRowVersion == 0
        || !idPattern.match(nodeId.toString()).hasMatch()
        || nodeId == QStringLiteral("unassigned"))
        return Result::failure(failure(persistence::DbErrorCode::InvalidData,
            QStringLiteral("节点草稿模型请求无效"),
            QStringLiteral("NODE_MODEL_REQUEST_INVALID")));
    const auto loaded = m_revisions.loadDraftRuntimeModelSource(revisionId);
    if (!loaded) return Result::failure(loaded.error());
    const auto &snapshot = loaded.value();
    if (snapshot.revision.rowVersion != expectedRevisionRowVersion
        || snapshot.revision.status != ProjectRevisionStatus::Draft)
        return Result::failure(failure(persistence::DbErrorCode::Conflict,
            QStringLiteral("草稿修订已变化或不可编辑"),
            QStringLiteral("NODE_MODEL_REVISION_CONFLICT")));
    const auto built = m_builder.build(toRuntimeSource(snapshot), nodeId);
    if (!built.valid()) return Result::failure(modelFailure(built.diagnosticCode));
    NodeDraftRuntimeModel result;
    result.projectId = snapshot.revision.projectId;
    result.revisionId = snapshot.revision.revisionId;
    result.nodeId = nodeId.toString();
    result.sourceRowVersion = snapshot.revision.rowVersion;
    result.modelJson = built.modelJson;
    result.modelSha256 = QCryptographicHash::hash(
        result.modelJson, QCryptographicHash::Sha256).toHex();
    return Result::success(std::move(result));
}

persistence::DbResult<PowerComm::ForwardWire::RuntimeBundle>
DraftRuntimeModelService::buildRealtimeBundleForNode(QStringView revisionId,
    quint64 expectedRevisionRowVersion, QStringView nodeId,
    const PowerComm::ForwardWire::RuntimePartitionPlan *previous, qsizetype pointsPerPartition,
    PowerComm::ForwardWire::RuntimePartitionPlan *validatedPlan)
{
    using Result = persistence::DbResult<PowerComm::ForwardWire::RuntimeBundle>;
    if (revisionId.isEmpty() || nodeId.isEmpty() || !expectedRevisionRowVersion)
        return Result::failure(modelFailure(QStringLiteral("REALTIME_BUNDLE_REQUEST_INVALID")));
    const auto loaded = m_revisions.loadDraftRealtimeBundleSource(revisionId);
    if (!loaded) return Result::failure(loaded.error());
    const auto &snapshot = loaded.value();
    if (snapshot.revision.rowVersion != expectedRevisionRowVersion
        || snapshot.revision.status != ProjectRevisionStatus::Draft)
        return Result::failure(failure(persistence::DbErrorCode::Conflict,
            QStringLiteral("草稿修订已变化或不可编辑"), QStringLiteral("REALTIME_BUNDLE_REVISION_CONFLICT")));
    for (const auto &point : snapshot.points) if (point.historyPolicy) {
        const auto &policy = *point.historyPolicy;
        if (!history::validateHistoryRecordPolicy(policy))
            return Result::failure(modelFailure(QStringLiteral("REALTIME_BUNDLE_HISTORY_UNSUPPORTED")));
    }
    QString error;
    auto bundle = m_builder.buildRealtimeBundle(toRuntimeSource(snapshot), revisionId,
        expectedRevisionRowVersion, nodeId, previous, &error, pointsPerPartition, validatedPlan);
    if (!bundle) return Result::failure(modelFailure(error));
    return Result::success(std::move(*bundle));
}

} // namespace powercommscada::project
