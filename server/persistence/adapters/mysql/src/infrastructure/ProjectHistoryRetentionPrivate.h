#pragma once
#include "HistoryRetentionPrivate.h"
#include <QJsonDocument>
#include <optional>

namespace powercommscada::persistence::mysql::history_retention {
inline bool retentionCutoffAllowed(realtime::UtcInstant cutoff,quint32 days) {
    const auto boundary=QDateTime::currentDateTimeUtc().addDays(-qint64(days));
    const realtime::UtcInstant latest{boundary.toSecsSinceEpoch(),quint32(boundary.time().msec())*1000000};
    return cutoff.seconds<latest.seconds||(cutoff.seconds==latest.seconds&&cutoff.nanos<=latest.nanos);
}
// The published engineering input is the sole project setting. Lock its current
// revision until the caller finishes inspecting or committing a deletion batch.
inline DbResult<std::optional<quint32>> projectRetentionDays(QSqlDatabase &db,QStringView projectId) {
    using R=DbResult<std::optional<quint32>>;
    QSqlQuery query(db);
    query.prepare(QStringLiteral("SELECT s.setup_json FROM projects p LEFT JOIN project_engineering_setups s ON s.revision_id=p.active_revision_id WHERE p.project_id=? FOR SHARE"));
    query.addBindValue(projectId.toString());
    if(!query.exec())return R::failure(error(DbErrorCode::Unavailable,"HISTORY_RETENTION_PROJECT_UNAVAILABLE"));
    if(!query.next()||query.value(0).isNull())return R::success(std::nullopt);
    QJsonParseError parse;const auto document=QJsonDocument::fromJson(query.value(0).toByteArray(),&parse);
    if(parse.error!=QJsonParseError::NoError||!document.isObject())return R::failure(error(DbErrorCode::InvalidData,"HISTORY_RETENTION_PROJECT_INVALID"));
    const auto value=document.object().value("historyRetentionDays");
    if(value.isUndefined())return R::success(std::nullopt);
    if(!value.isDouble()||value.toDouble()!=value.toInt()||value.toInt()<1||value.toInt()>36500)
        return R::failure(error(DbErrorCode::InvalidData,"HISTORY_RETENTION_PROJECT_INVALID"));
    return R::success(quint32(value.toInt()));
}
}
