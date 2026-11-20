#include "powercommscada/alarm/AlarmCoverageEvidence.h"
#include <QJsonArray>
#include <QRegularExpression>
#include <QSet>
#include <limits>

namespace powercommscada::alarm {
bool validateAlarmCoverageEvidence(const AlarmRule &rule, const QJsonObject &evidence)
{
    static const QRegularExpression id(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._:-]{0,63}\\z"));
    static const QRegularExpression number(QStringLiteral("\\A(0|[1-9][0-9]*)\\z"));
    const auto validNumber = [&](const QJsonValue &value, bool positive) {
        bool ok = false; const auto parsed = value.toString().toULongLong(&ok);
        return value.isString() && number.match(value.toString()).hasMatch() && ok
            && (!positive || parsed > 0) && parsed < std::numeric_limits<quint64>::max();
    };
    if (connectionAlarm(rule) || rule.calculation || !validateAlarmRule(rule)
        || evidence.size() != 7 || evidence["schemaVersion"] != QJsonValue(1)
        || !evidence["identity"].isObject() || !validNumber(evidence["sessionEpoch"], true)
        || !validNumber(evidence["sequence"], false) || !evidence["pointIds"].isArray()) return false;
    const auto identity = evidence["identity"].toObject();
    if (identity.size() != 5 || identity["projectId"] != rule.projectId
        || identity["nodeId"] != rule.nodeId || identity["configRevision"] != rule.configRevision
        || !id.match(identity["instanceId"].toString()).hasMatch()
        || !id.match(identity["streamId"].toString()).hasMatch()
        || !id.match(evidence["snapshotId"].toString()).hasMatch()) return false;
    const auto digest = evidence["catalogSha256"].toString().toLatin1();
    if (digest.size() != 64 || QByteArray::fromHex(digest).toHex() != digest) return false;
    const auto points = evidence["pointIds"].toArray();
    if (points.isEmpty() || points.size() > 128) return false;
    QSet<QString> dependencies{rule.pointId};
    for (const auto &ref : alarmRuleReferences(rule)) dependencies.insert(ref.pointId);
    QString previous;
    for (const auto &point : points) {
        const auto text = point.toString();
        if (!id.match(text).hasMatch() || !dependencies.contains(text) || (!previous.isEmpty() && text <= previous)) return false;
        previous = text;
    }
    return true;
}
QJsonObject alarmCoverageEvidence(const realtime::PointPartitionSnapshot &snapshot, QStringList points)
{
    if (!snapshot.coverage || !snapshot.sessionEpoch || !snapshot.nextSequence
        || snapshot.availability != realtime::PartitionAvailability::Current) return {};
    points.sort(); points.removeDuplicates();
    QJsonArray missing;
    for (const auto &id : points) {
        const auto entry = snapshot.coverage->entries.constFind(id);
        if (entry == snapshot.coverage->entries.cend()
            || entry->availability == realtime::PointAvailability::Current) return {};
        missing.append(id);
    }
    const auto &i = snapshot.identity;
    return {{"schemaVersion", 1}, {"identity", QJsonObject{{"projectId", i.projectId}, {"nodeId", i.nodeId},
        {"instanceId", i.instanceId}, {"configRevision", i.configRevision}, {"streamId", i.streamId}}},
        {"sessionEpoch", QString::number(snapshot.sessionEpoch)}, {"sequence", QString::number(snapshot.nextSequence-1)},
        {"snapshotId", snapshot.snapshotId}, {"catalogSha256", QString::fromLatin1(snapshot.coverage->catalogDigest.toHex())},
        {"pointIds", missing}};
}
QJsonObject alarmCoverageEvidence(const realtime::PointPartitionView &view, QStringList points)
{
    if (!view || view.catalogDigest().size() != 32 || !view.sessionEpoch() || !view.nextSequence()
        || view.availability() != realtime::PartitionAvailability::Current) return {};
    points.sort(); points.removeDuplicates();
    QJsonArray missing;
    for (const auto &id : points) {
        const auto evidence = view.evidence(id);
        if (!evidence || evidence->availability == realtime::PointAvailability::Current) return {};
        missing.append(id);
    }
    const auto &i = view.identity();
    return {{"schemaVersion", 1}, {"identity", QJsonObject{{"projectId", i.projectId}, {"nodeId", i.nodeId},
        {"instanceId", i.instanceId}, {"configRevision", i.configRevision}, {"streamId", i.streamId}}},
        {"sessionEpoch", QString::number(view.sessionEpoch())}, {"sequence", QString::number(view.nextSequence()-1)},
        {"snapshotId", view.snapshotId()}, {"catalogSha256", QString::fromLatin1(view.catalogDigest().toHex())},
        {"pointIds", missing}};
}
} // namespace powercommscada::alarm
