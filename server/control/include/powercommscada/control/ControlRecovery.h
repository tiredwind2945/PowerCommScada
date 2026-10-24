#pragma once
#include "powercommscada/control/Control.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>

namespace powercommscada::control {
// Operational evidence is separate from the immutable original command. Import
// archives these records; it never recreates a live resource claim or approval.
struct ControlRecoveryRecord {
    QString projectId, recordId, commandId, kind, resourceKey;
    quint64 rowVersion = 1;
    bool archived = false, occupied = false;
    QJsonObject payload;
};
inline constexpr qsizetype MaximumControlRecoveryBytes = 256 * 1024;
inline QByteArray recoveryCanonical(const QJsonObject &value) { return QJsonDocument(value).toJson(QJsonDocument::Compact); }
inline QString recoveryDigest(const QJsonObject &value) { return QString::fromLatin1(QCryptographicHash::hash(recoveryCanonical(value),QCryptographicHash::Sha256).toHex()); }
inline QString recoveryRecordId(QStringView kind, QStringView command, QStringView suffix = {}) {
    return QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(QJsonArray{kind.toString(),command.toString(),suffix.toString()}).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex());
}
inline bool validateControlRecoveryRecord(const ControlRecoveryRecord &r) {
    static const QRegularExpression hash("\\A[a-f0-9]{64}\\z");
    if (!isControlIdentifier(r.projectId)||!isControlIdentifier(r.recordId)||!isControlIdentifier(r.commandId)||!r.rowVersion
        || !QStringList{"execution","release","occupancy"}.contains(r.kind)||r.payload.isEmpty()
        ||recoveryCanonical(r.payload).size()>MaximumControlRecoveryBytes) return false;
    if(r.kind=="occupancy")return hash.match(r.resourceKey).hasMatch()&&r.payload["resource"].isArray()
        &&!r.payload["resource"].toArray().isEmpty()&&r.resourceKey==recoveryDigest({{"resource",r.payload["resource"]}});
    if(!r.resourceKey.isEmpty()||r.occupied)return false;
    if(r.kind=="execution")return r.payload["request"].isObject()&&r.payload["request"].toObject()["projectId"]==r.projectId
        &&r.payload["request"].toObject()["commandId"]==r.commandId&&hash.match(r.payload["executionSha256"].toString()).hasMatch();
    const auto &p=r.payload;
    return p["schemaVersion"]==QJsonValue(1)&&p["projectId"]==r.projectId&&p["commandId"]==r.commandId
        &&p["operationId"]==r.recordId&&p["rowVersion"]==QString::number(r.rowVersion)
        &&QStringList{"awaiting_approval","applying","node_released","completed","reconciliation_required"}.contains(p["status"].toString())
        &&p["reviewVersion"].isString()&&p["reviewVersion"].toString().toULongLong()>0
        &&p["requestedActor"].isObject()&&p["evidence"].isObject()&&p["reviews"].isArray()&&p["reviews"].toArray().size()<=32;
}
inline QJsonObject controlRecoveryRecordToJson(const ControlRecoveryRecord &r) {
    return {{"schemaVersion",1},{"projectId",r.projectId},{"recordId",r.recordId},{"commandId",r.commandId},{"kind",r.kind},
        {"rowVersion",QString::number(r.rowVersion)},{"archived",r.archived},{"occupied",r.occupied},{"resourceKey",r.resourceKey},{"payload",r.payload}};
}
inline bool decodeControlRecoveryRecord(const QJsonObject &v,ControlRecoveryRecord *r) {
    if(!r||v.size()!=10||v["schemaVersion"]!=QJsonValue(1)||!v["archived"].isBool()||!v["occupied"].isBool()||!v["payload"].isObject())return false;
    ControlRecoveryRecord x;x.projectId=v["projectId"].toString();x.recordId=v["recordId"].toString();x.commandId=v["commandId"].toString();x.kind=v["kind"].toString();
    x.resourceKey=v["resourceKey"].toString();x.rowVersion=v["rowVersion"].toString().toULongLong();x.archived=v["archived"].toBool();x.occupied=v["occupied"].toBool();x.payload=v["payload"].toObject();
    if(v["rowVersion"]!=QString::number(x.rowVersion)||!validateControlRecoveryRecord(x))return false;*r=std::move(x);return true;
}
}
