#pragma once

#include "CalculationPersistencePrivate.h"
#include "ForwardingPersistencePrivate.h"

#include <QSet>
#include <QSqlQuery>

namespace powercommscada::persistence::mysql {

// The caller holds the revision write lock. Never infer node ownership from
// uploaded runtime bytes: enabled physical channels and explicit calculated
// forwarding targets in the same authoritative revision establish it.
inline DbResult<QSet<QString>> authoritativePublicationNodes(QSqlDatabase &database,
    QStringView projectId, QStringView revisionId)
{
    using Result = DbResult<QSet<QString>>;
    const auto invalid = [](QString diagnostic) {
        return Result::failure({DbErrorCode::InvalidData,
            QStringLiteral("发布节点归属配置无效"), std::move(diagnostic), false});
    };
    const auto unavailable = [](QString diagnostic) {
        return Result::failure({DbErrorCode::Unavailable,
            QStringLiteral("无法核验发布节点归属"), std::move(diagnostic), true});
    };
    const auto calculations = validateCalculationReferences(database, projectId, revisionId);
    if (!calculations) return Result::failure(calculations.error());
    const auto references = validateForwardingReferences(database, projectId, revisionId);
    if (!references) return Result::failure(references.error());
    QSet<QString> nodes;
    QSqlQuery channels(database);
    channels.prepare(QStringLiteral("SELECT node_id FROM project_channels "
        "WHERE revision_id=? AND enabled=1 ORDER BY channel_id LIMIT 257 FOR UPDATE"));
    channels.addBindValue(revisionId.toString());
    if (!channels.exec()) return unavailable(QStringLiteral("PUBLICATION_NODES_CHANNEL_READ_FAILED"));
    qsizetype count = 0;
    while (channels.next()) {
        const auto node = channels.value(0).toString();
        if (++count > 256 || !project::isForwardingIdentifier(node) || node == u"unassigned")
            return invalid(QStringLiteral("PUBLICATION_NODES_CHANNEL_INVALID"));
        nodes.insert(node);
    }
    if (channels.lastError().isValid())
        return unavailable(QStringLiteral("PUBLICATION_NODES_CHANNEL_READ_FAILED"));
    channels.finish();
    QSqlQuery stored(database);
    stored.prepare(QStringLiteral("SELECT configuration_json FROM project_forwarding_configs "
        "WHERE revision_id=? FOR UPDATE"));
    stored.addBindValue(revisionId.toString());
    if (!stored.exec()) return unavailable(QStringLiteral("PUBLICATION_NODES_FORWARDING_READ_FAILED"));
    if (stored.next()) {
        project::ForwardingConfiguration configuration;
        if (!project::decodeForwardingConfiguration(stored.value(0).toByteArray(), &configuration)
            || configuration.projectId != projectId)
            return invalid(QStringLiteral("PUBLICATION_NODES_FORWARDING_INVALID"));
        QHash<QString, QString> destinations;
        for (const auto &destination : configuration.destinations)
            if (destination.enabled) destinations.insert(destination.destinationId, destination.nodeId);
        for (const auto &mapping : configuration.mappings) {
            if (!mapping.enabled || mapping.sourceKind != u"calculated"
                || !destinations.contains(mapping.destinationId)) continue;
            const auto node = destinations.value(mapping.destinationId);
            if (!project::isForwardingIdentifier(node) || node == u"unassigned")
                return invalid(QStringLiteral("PUBLICATION_NODES_DERIVED_INVALID"));
            nodes.insert(node);
        }
    }
    if (stored.lastError().isValid())
        return unavailable(QStringLiteral("PUBLICATION_NODES_FORWARDING_READ_FAILED"));
    return Result::success(std::move(nodes));
}

} // namespace powercommscada::persistence::mysql
