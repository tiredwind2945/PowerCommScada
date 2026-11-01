#include "powercommscada/integration/forward/ConfigState.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

namespace powercommscada::integration::forward_ {
namespace {
bool id(const QString &s) {
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._:-]{0,63}\\z"));
    return pattern.match(s).hasMatch();
}
bool valid(const ConfigStateQuery &q) {
    return id(q.requestId) && id(q.projectId) && id(q.nodeId) && id(q.instanceId) && q.sessionEpoch;
}
}
bool ConfigStateCodec::matches(const ConfigStateQuery &a, const ConfigStateQuery &b) {
    return a.requestId == b.requestId && a.projectId == b.projectId && a.nodeId == b.nodeId
        && a.instanceId == b.instanceId && a.sessionEpoch == b.sessionEpoch;
}
bool ConfigStateCodec::encodeQuery(const ConfigStateQuery &q, QByteArray *out) {
    if (!out || !valid(q)) return false;
    *out = QJsonDocument(QJsonObject{{"protocolVersion", "1"}, {"schemaVersion", 1},
        {"messageType", "QueryConfigState"}, {"requestId", q.requestId},
        {"projectId", q.projectId}, {"nodeId", q.nodeId}, {"instanceId", q.instanceId},
        {"sessionEpoch", QString::number(q.sessionEpoch)}}).toJson(QJsonDocument::Compact);
    return true;
}
bool ConfigStateCodec::decodeState(QByteArrayView bytes, ConfigState *out) {
    if (!out || bytes.empty() || bytes.size() > 4096) return false;
    const auto doc = QJsonDocument::fromJson(bytes.toByteArray());
    if (!doc.isObject()) return false;
    const auto o = doc.object();
    if (o.size() != 12 || o.value("protocolVersion") != "1" || o.value("schemaVersion") != 1
        || o.value("messageType") != "ConfigState") return false;
    ConfigState s;
    s.query = {o.value("requestId").toString(), o.value("projectId").toString(),
        o.value("nodeId").toString(), o.value("instanceId").toString(), 0};
    bool ok = false;
    const auto epoch = o.value("sessionEpoch").toString();
    s.query.sessionEpoch = epoch.toULongLong(&ok);
    if (!ok || QString::number(s.query.sessionEpoch) != epoch || !valid(s.query)) return false;
    s.empty = o.value("state") == "empty";
    s.committed = o.value("state") == "committed";
    if (s.committed) {
        s.publicationId = o.value("publicationId").toString();
        s.actualRevision = o.value("actualRevision").toString();
        s.modelSha256 = o.value("modelSha256").toString().toLatin1();
        static const QRegularExpression hash(QStringLiteral("\\A[0-9a-f]{64}\\z"));
        if (!id(s.publicationId) || !id(s.actualRevision)
            || !hash.match(QString::fromLatin1(s.modelSha256)).hasMatch()) return false;
    } else if ((o.value("state") != "unknown" && !s.empty) || !o.value("publicationId").isNull()
               || !o.value("actualRevision").isNull() || !o.value("modelSha256").isNull()) return false;
    *out = std::move(s);
    return true;
}
} // namespace powercommscada::integration::forward_
