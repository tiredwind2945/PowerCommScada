#pragma once
// Included after forwarding_private error helpers. Caller holds revision lock.
namespace powercommscada::persistence::mysql {
inline DbResult<void> validateForwardingRangeReferences(QSqlDatabase &database,
    QStringView projectId, QStringView revisionId, const project::ForwardingConfiguration &configuration,
    const project::LogicalPoint *replacement, const project::Channel *replacementChannel,
    QStringView deletedPointId, QStringView deletedChannelId)
{
    using namespace forwarding_private;
    if (configuration.iec104Ranges.isEmpty()) return DbResult<void>::success();
    QDeadlineTimer deadline(project::forwardingBudgetMillis(configuration));
    QHash<QString, const project::ForwardingDestination *> destinations;
    for (const auto &d : configuration.destinations) destinations.insert(d.destinationId, &d);
    QSet<QString> channels;
    for (const auto &range : configuration.iec104Ranges) {
        if (range.sourceChannelId == deletedChannelId) return invalid(QStringLiteral("FORWARDING_RANGE_CHANNEL_REFERENCED"));
        QSqlQuery query(database);
        query.prepare(QStringLiteral("SELECT node_id,enabled,channel_role,protocol_id,protocol_config FROM project_channels WHERE revision_id=? AND channel_id=?"));
        query.addBindValue(revisionId.toString()); query.addBindValue(range.sourceChannelId);
        if (!query.exec()) return queryFailure(QStringLiteral("FORWARDING_RANGE_CHANNEL_READ"));
        if (!query.next()) return invalid(QStringLiteral("FORWARDING_RANGE_CHANNEL_MISSING"));
        auto node=query.value(0).toString(); bool enabled=query.value(1).toBool();
        auto role=query.value(2).toString(),protocol=query.value(3).toString(); bool configured=!query.value(4).isNull();
        if (replacementChannel && replacementChannel->channelId == range.sourceChannelId) {
            node=replacementChannel->nodeId; enabled=replacementChannel->enabled;
            role=project::channelRoleName(replacementChannel->role); protocol=replacementChannel->protocolId;
            configured=replacementChannel->iec104Client.has_value();
        }
        const auto *d=destinations.value(range.destinationId);
        if (protocol!=u"iec104" || role==u"forward" || !configured
            || (range.enabled && d->enabled && (!enabled || node!=d->nodeId)))
            return invalid(QStringLiteral("FORWARDING_RANGE_CHANNEL_SCOPE"));
        channels.insert(range.sourceChannelId);
    }
    QString after = QStringLiteral("");
    qsizetype total=0;
    bool replacedExisting=false;
    QSet<QString> outputAddresses, mappingIds, matchedRanges;
    for (const auto &m:configuration.mappings) mappingIds.insert(m.mappingId);
    for (;;) {
        if (deadline.hasExpired()) return timedOut();
        QSqlQuery query(database);
        query.prepare(QStringLiteral("SELECT point_id,point_type,iec104_inputs FROM logical_points WHERE revision_id=? AND point_id>? ORDER BY point_id LIMIT 500"));
        query.addBindValue(revisionId.toString()); query.addBindValue(after);
        if (!query.exec()) return queryFailure(QStringLiteral("FORWARDING_RANGE_POINT_READ"));
        qsizetype count=0;
        while (query.next()) {
            ++count; if (++total>project::MaximumForwardingRangePoints) return invalid(QStringLiteral("FORWARDING_RANGE_SOURCE_CAPACITY"));
            project::LogicalPoint p; p.projectId=projectId.toString();p.revisionId=revisionId.toString();p.pointId=query.value(0).toString();after=p.pointId;
            if (!project::parseLogicalPointType(query.value(1).toString(),&p.type)
                || (!query.value(2).isNull()&&!project::decodeIec104InputBindings(query.value(2).toByteArray(),&p.iec104Inputs)))
                return invalid(QStringLiteral("FORWARDING_RANGE_POINT_INVALID"));
            QVector<project::ForwardingMapping> expanded;
            if (!project::expandForwardingRangesForPoint(configuration,p,&expanded)) return invalid(QStringLiteral("FORWARDING_RANGE_POINT_INVALID"));
            if (!expanded.isEmpty() && p.pointId==deletedPointId) return invalid(QStringLiteral("FORWARDING_RANGE_POINT_REFERENCED"));
            if (replacement && replacement->pointId==p.pointId) {
                replacedExisting=true;
                QVector<project::ForwardingMapping> next;
                if (!project::expandForwardingRangesForPoint(configuration,*replacement,&next) || next.size()!=expanded.size())
                    return invalid(QStringLiteral("FORWARDING_RANGE_POINT_REFERENCED"));
                for (qsizetype i=0;i<next.size();++i)
                    if (next[i].mappingId!=expanded[i].mappingId || next[i].iec104Address->ioa!=expanded[i].iec104Address->ioa)
                        return invalid(QStringLiteral("FORWARDING_RANGE_POINT_REFERENCED"));
                p=*replacement;expanded=std::move(next);
            }
            for (const auto &m:expanded) {
                const auto address=m.destinationId+'/'+QString::number(m.iec104Address->ioa);
                if (outputAddresses.contains(address)||mappingIds.contains(m.mappingId)) return invalid(QStringLiteral("FORWARDING_RANGE_DUPLICATE_SOURCE"));
                outputAddresses.insert(address);mappingIds.insert(m.mappingId);
            }
            for (const auto &r:configuration.iec104Ranges)
                for (const auto &input:p.iec104Inputs)
                    if(input.channelId==r.sourceChannelId && input.typeId==r.sourceTypeId && input.ioa>=r.firstInputIoa && input.ioa<=r.lastInputIoa)
                        matchedRanges.insert(r.rangeId);
        }
        if (query.lastError().isValid()) return queryFailure(QStringLiteral("FORWARDING_RANGE_POINT_READ"));
        if (count<500) break;
    }
    // A newly inserted point is not in the locked draft scan yet. Validate its
    // expansion against all existing reservations before the caller writes it.
    if (replacement && !replacedExisting) {
        QVector<project::ForwardingMapping> expanded;
        if (++total>project::MaximumForwardingRangePoints || !project::expandForwardingRangesForPoint(configuration,*replacement,&expanded))
            return invalid(QStringLiteral("FORWARDING_RANGE_POINT_INVALID"));
        for (const auto &m:expanded) {
            const auto address=m.destinationId+'/'+QString::number(m.iec104Address->ioa);
            if (outputAddresses.contains(address)||mappingIds.contains(m.mappingId))
                return invalid(QStringLiteral("FORWARDING_RANGE_DUPLICATE_SOURCE"));
            outputAddresses.insert(address);mappingIds.insert(m.mappingId);
        }
        for (const auto &r:configuration.iec104Ranges)
            for (const auto &input:replacement->iec104Inputs)
                if(input.channelId==r.sourceChannelId && input.typeId==r.sourceTypeId && input.ioa>=r.firstInputIoa && input.ioa<=r.lastInputIoa)
                    matchedRanges.insert(r.rangeId);
    }
    for (const auto &r:configuration.iec104Ranges)
        if (r.enabled && destinations.value(r.destinationId)->enabled && !matchedRanges.contains(r.rangeId))
            return invalid(QStringLiteral("FORWARDING_RANGE_EMPTY"));
    return DbResult<void>::success();
}
}
