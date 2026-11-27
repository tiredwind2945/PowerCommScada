#pragma once

#include "MmsEngineeringOriginsPrivate.h"
#include "powercomm/forwardwire/RuntimePartitionPlan.h"
#include "powercommscada/integration/forward/RuntimeModelValidator.h"
#include "powercommscada/project/SclAcquisition.h"
#include <QCryptographicHash>
#include <QSet>

namespace powercommscada::persistence::mysql {

inline std::optional<integration::forward_::PublishedInputBinding> mmsPartitionInput(
    const QString &pointId, const QJsonObject &origin)
{
    static const QHash<QString,QString> kinds{{"single_point","singlePoint"},{"double_point","doublePoint"},
                                               {"analog","float64"},{"integer","int64"}};
    const auto kind = kinds.value(origin["mmsType"].toString());
    const auto channel = origin["channelId"].toString();
    if (channel.isEmpty() || kind.isEmpty()) return std::nullopt;
    return integration::forward_::PublishedInputBinding{
        project::sclBindingId(pointId), channel, 0, 0, true, QStringLiteral("iec61850"), kind};
}

// The caller establishes access to the revision. Match generated provenance to
// membership in the exact stored plan, including the node and binding identity.
inline bool appendMmsPartitionInputs(QSqlDatabase &db, QStringView projectId, QStringView revisionId,
    QStringView nodeId, std::optional<quint64> sourceVersion, const QStringList &selected,
    QHash<QString, integration::forward_::PublishedInputBinding> &inputs)
{
    using namespace PowerComm::ForwardWire;
    QSqlQuery query(db);
    query.prepare("SELECT CASE WHEN OCTET_LENGTH(b.plan_bytes)<=33554432 THEN b.plan_bytes END,"
                  "b.plan_sha256,b.source_row_version FROM project_runtime_bundles b "
                  "WHERE b.project_id=? AND b.revision_id=? AND b.node_id=? AND EXISTS "
                  "(SELECT 1 FROM project_channels c WHERE c.revision_id=b.revision_id "
                  "AND c.node_id=b.node_id AND c.protocol_id='iec61850' AND c.enabled=1)");
    query.addBindValue(projectId.toString());
    query.addBindValue(revisionId.toString());
    query.addBindValue(nodeId.toString());
    if (!query.exec()) return false;
    if (!query.next()) return !query.lastError().isValid();
    const auto bytes = query.value(0).toByteArray();
    const auto version = query.value(2).toULongLong();
    if ((sourceVersion && version != *sourceVersion) || bytes.isEmpty() ||
        QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex() != query.value(1).toByteArray()) return false;
    query.finish();
    const auto plan = decodeRuntimePartitionPlan(bytes);
    if (!plan || plan->projectId != projectId || plan->revisionId != revisionId ||
        plan->nodeId != nodeId || plan->sourceRowVersion != version) return false;
    QJsonObject origins;
    if (!loadMmsEngineeringOrigins(db, revisionId, origins)) return false;
    const QSet<QString> filter(selected.begin(), selected.end());
    for (const auto &partition : plan->partitions) {
        for (const auto &entry : partition.points) {
            if (!filter.isEmpty() && !filter.contains(entry.pointId)) continue;
            const auto origin = origins.value(entry.pointId).toObject();
            if (origin.isEmpty()) continue;
            const auto input = mmsPartitionInput(entry.pointId, origin);
            if (!input || inputs.contains(entry.pointId) || input->channelId != entry.channelId ||
                input->bindingId != entry.bindingId) return false;
            inputs.insert(entry.pointId, *input);
        }
    }
    return true;
}
}
