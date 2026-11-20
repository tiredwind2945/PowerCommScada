#pragma once

#include "powercommscada/control/Control.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSqlError>
#include <QSet>

namespace powercommscada::persistence::mysql {
// Internal storage format only. Package and HTTP codecs always see the complete
// domain record. A legacy reader rejects this marker rather than silently seeing
// an empty configuration. The caller owns the revision transaction/snapshot.
inline QByteArray controlConfigurationDigest(const QJsonObject &value)
{
    return QCryptographicHash::hash(QJsonDocument(value).toJson(QJsonDocument::Compact),
        QCryptographicHash::Sha256).toHex();
}
struct ControlConfigurationIndex {
    int targetCount=0,sceneCount=0,equipmentCount=0;
    qint64 targetOrdinal=-1,sceneOrdinal=-1;
    QJsonArray manifest;
};
inline std::optional<ControlConfigurationIndex> readControlConfigurationIndex(QSqlDatabase &db,QStringView revisionId)
{
    QSqlQuery q(db);
    q.prepare("SELECT item_kind,item_id,equipment_id,item_ordinal,record_sha256,OCTET_LENGTH(record_json) FROM project_control_items WHERE revision_id=? ORDER BY item_kind,item_ordinal LIMIT 10101");
    q.addBindValue(revisionId.toString());if(!q.exec())return {};
    ControlConfigurationIndex index;QSet<QString> equipment;qsizetype bytes=1024;
    while(q.next()){
        const auto kind=q.value(0).toString(),id=q.value(1).toString(),device=q.value(2).toString();
        const auto ordinal=q.value(3).toLongLong();const auto digest=q.value(4).toByteArray();const auto size=q.value(5).toLongLong();
        if((kind!="target"&&kind!="scene")||!control::isControlIdentifier(id)||ordinal<0||ordinal>=2147483647
            ||digest.size()!=64||QByteArray::fromHex(digest).toHex()!=digest||size<1||size>control::MaximumControlCommandBytes)return {};
        auto &last=kind=="target"?index.targetOrdinal:index.sceneOrdinal;
        if(ordinal<=last)return {};last=ordinal;
        if(kind=="target"){++index.targetCount;if(!device.isEmpty())equipment.insert(device);}
        else{++index.sceneCount;if(!device.isEmpty())return {};}
        bytes+=size+2;if(bytes>control::MaximumDeviceOperationBytes)return {};
        if(index.targetCount>control::MaximumDeviceOperationTargets||index.sceneCount>control::MaximumDeviceOperationScenes||equipment.size()>control::MaximumDeviceOperationEquipment)return {};
        index.manifest.append(QJsonArray{kind,id,device,double(ordinal),QString::fromLatin1(digest)});
    }
    if(q.lastError().isValid())return {};index.equipmentCount=equipment.size();return index;
}
inline QByteArray controlConfigurationHeader(const control::ControlTargetSet &metadata,const ControlConfigurationIndex &index)
{
    auto header=metadata;header.schemaVersion=2;header.targets.clear();header.scenes.clear();
    auto value=control::controlTargetSetToJson(header);value["itemStorageVersion"]=2;
    value["targetCount"]=index.targetCount;value["sceneCount"]=index.sceneCount;
    value["contentSha256"]=QString::fromLatin1(controlConfigurationDigest({{"header",value},{"items",index.manifest}}));
    return QJsonDocument(value).toJson(QJsonDocument::Compact);
}
inline QByteArray controlConfigurationHeader(const control::ControlTargetSet &set)
{
    if (set.schemaVersion == 1) return control::encodeControlTargetSet(set);
    if (!control::validateControlTargetSet(set)) return {};
    auto value = control::controlTargetSetToJson(set);
    QJsonArray manifest;
    for (const auto &kind : {QStringLiteral("scene"),QStringLiteral("target")}) {
        const auto rows=value[kind=="target"?"targets":"scenes"].toArray();
        for(qsizetype i=0;i<rows.size();++i){const auto row=rows[i].toObject();
            manifest.append(QJsonArray{kind,row[kind=="target"?"targetId":"sceneId"],
                kind=="target"?row["equipmentId"].toString():QStringLiteral(""),double(i),QString::fromLatin1(controlConfigurationDigest(row))});}
    }
    value["targets"] = QJsonArray{};
    value.remove("scenes");
    value["itemStorageVersion"] = 2;
    value["targetCount"] = set.targets.size();
    value["sceneCount"] = set.scenes.size();
    value["contentSha256"] = QString::fromLatin1(controlConfigurationDigest({{"header",value},{"items",manifest}}));
    return QJsonDocument(value).toJson(QJsonDocument::Compact);
}
inline bool writeControlConfigurationItems(QSqlDatabase &db, const control::ControlTargetSet &set)
{
    QSqlQuery q(db);
    q.prepare("DELETE FROM project_control_items WHERE revision_id=?");
    q.addBindValue(set.revisionId);
    if (!q.exec()) return false;
    if (set.schemaVersion == 1) return true;
    const auto value = control::controlTargetSetToJson(set);
    for (const auto &kind : {QStringLiteral("target"), QStringLiteral("scene")}) {
        const auto rows = value[kind == "target" ? "targets" : "scenes"].toArray();
        // 100 rows / at most 3.2 MiB per statement, independent of total capacity.
        for (qsizetype begin = 0; begin < rows.size(); begin += 100) {
            QStringList placeholders;
            const auto end = std::min(begin + 100, rows.size());
            for (auto i = begin; i < end; ++i) placeholders.append("(?,?,?,?,?,?,?)");
            q.prepare("INSERT INTO project_control_items(revision_id,item_kind,item_id,equipment_id,item_ordinal,record_json,record_sha256) VALUES " + placeholders.join(','));
            for (auto i = begin; i < end; ++i) {
                const auto row = rows[i].toObject();
                const auto bytes = QJsonDocument(row).toJson(QJsonDocument::Compact);
                if (bytes.isEmpty() || bytes.size() > control::MaximumControlCommandBytes) return false;
                q.addBindValue(set.revisionId); q.addBindValue(kind);
                q.addBindValue(row[kind == "target" ? "targetId" : "sceneId"].toString());
                q.addBindValue(kind == "target" ? row["equipmentId"].toString() : QStringLiteral(""));
                q.addBindValue(i); q.addBindValue(bytes);
                q.addBindValue(controlConfigurationDigest(row));
            }
            if (!q.exec()) return false;
        }
    }
    return true;
}
inline bool decodeStoredControlTargets(QSqlDatabase &db, QByteArrayView bytes,
    control::ControlTargetSet *out)
{
    if (!out || bytes.size() > control::MaximumDeviceOperationBytes) return false;
    auto value = QJsonDocument::fromJson(bytes.toByteArray()).object();
    if (!value.contains("itemStorageVersion")) return control::decodeControlTargetSet(bytes, out);
    const int storageVersion=value["itemStorageVersion"].toInt();
    const auto originalHeader=value;
    if ((value["itemStorageVersion"] != 1 && value["itemStorageVersion"] != 2) || value["schemaVersion"] != 2
        || !value["targets"].isArray() || !value["targets"].toArray().isEmpty()
        || value.contains("scenes")) return false;
    const auto targetCount = value.take("targetCount");
    const auto sceneCount = value.take("sceneCount");
    if (!targetCount.isDouble() || targetCount.toDouble() != targetCount.toInt(-1)
        || targetCount.toInt() < 0 || targetCount.toInt() > control::MaximumDeviceOperationTargets
        || !sceneCount.isDouble() || sceneCount.toDouble() != sceneCount.toInt(-1)
        || sceneCount.toInt() < 0 || sceneCount.toInt() > control::MaximumDeviceOperationScenes) return false;
    const auto digest = value.take("contentSha256").toString().toLatin1();
    value.remove("itemStorageVersion");
    control::ControlTargetSet header;
    if (!control::decodeControlTargetSet(QJsonDocument(value).toJson(QJsonDocument::Compact), &header)) return false;
    QSqlQuery q(db);
    q.prepare("SELECT item_kind,item_id,equipment_id,item_ordinal,record_json,record_sha256 FROM project_control_items WHERE revision_id=? ORDER BY item_kind,item_ordinal LIMIT 10101");
    q.addBindValue(header.revisionId);
    if (!q.exec()) return false;
    QJsonArray targets, scenes, manifest;
    QHash<QString,qint64> lastOrdinal;
    qsizetype totalBytes = bytes.size();
    while (q.next()) {
        const auto kind = q.value(0).toString();
        if (kind != "target" && kind != "scene") return false;
        auto &rows = kind == "target" ? targets : scenes;
        const auto record = q.value(4).toByteArray();
        totalBytes += record.size();
        if (record.size() > control::MaximumControlCommandBytes || totalBytes > control::MaximumDeviceOperationBytes
            || (storageVersion==1 ? q.value(3).toLongLong()!=rows.size()
                : q.value(3).toLongLong()<=lastOrdinal.value(kind,-1))) return false;
        lastOrdinal[kind]=q.value(3).toLongLong();
        QJsonParseError error;
        const auto doc = QJsonDocument::fromJson(record, &error);
        if (error.error != QJsonParseError::NoError || !doc.isObject()) return false;
        const auto row = doc.object();
        if (controlConfigurationDigest(row) != q.value(5).toByteArray()
            || row[kind == "target" ? "targetId" : "sceneId"].toString() != q.value(1).toString()
            || (kind == "target" ? row["equipmentId"].toString() : QString{}) != q.value(2).toString()) return false;
        manifest.append(QJsonArray{kind,q.value(1).toString(),q.value(2).toString(),double(q.value(3).toLongLong()),QString::fromLatin1(q.value(5).toByteArray())});
        rows.append(row);
    }
    if (q.lastError().isValid() || targets.size() != targetCount.toInt() || scenes.size() != sceneCount.toInt()) return false;
    value["targets"] = targets;
    if (!scenes.isEmpty()) value["scenes"] = scenes;
    auto manifestHeader=originalHeader;manifestHeader.remove("contentSha256");
    const auto actualDigest=storageVersion==1?controlConfigurationDigest(value):controlConfigurationDigest({{"header",manifestHeader},{"items",manifest}});
    return actualDigest == digest
        && control::decodeControlTargetSet(QJsonDocument(value).toJson(QJsonDocument::Compact), out);
}
}
