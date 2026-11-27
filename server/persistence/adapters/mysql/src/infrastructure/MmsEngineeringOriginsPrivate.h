#pragma once
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSqlError>
#include <QSqlQuery>

namespace powercommscada::persistence::mysql {
// The revision transaction owns this read. Return only provenance, never the
// compressed station file, to the forwarding picker and reference validator.
inline bool loadMmsEngineeringOrigins(QSqlDatabase &db, QStringView revision, QJsonObject &origins) {
    QSqlQuery query(db);
    query.prepare("SELECT JSON_EXTRACT(CONVERT(setup_json USING utf8mb4),'$.generated.origins'),"
                  "JSON_EXTRACT(CONVERT(setup_json USING utf8mb4),'$.generated.pointStorage') "
                  "FROM project_engineering_setups WHERE revision_id=?");
    query.addBindValue(revision.toString());
    if (!query.exec()) return false;
    if (!query.next()) return !query.lastError().isValid();
    const auto inlineOrigins=QJsonDocument::fromJson(query.value(0).toByteArray()).object();
    for (auto it=inlineOrigins.begin();it!=inlineOrigins.end();++it)
        if (it.value().toObject().contains("mmsType")) origins.insert(it.key(),it.value());
    if (query.value(1).isNull()) return true;
    query.finish();
    query.prepare("SELECT point_id,origin_json FROM project_engineering_point_baselines "
                  "WHERE revision_id=? AND JSON_CONTAINS_PATH(origin_json,'one','$.mmsType') LIMIT 200001");
    query.addBindValue(revision.toString());
    if (!query.exec()) return false;
    while (query.next()) {
        const auto id=query.value(0).toString();
        const auto origin=QJsonDocument::fromJson(query.value(1).toByteArray()).object();
        if (id.isEmpty() || origins.contains(id) || !origin.contains("mmsType") || origins.size()>=200000) return false;
        origins.insert(id,origin);
    }
    return !query.lastError().isValid();
}
}
