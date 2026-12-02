#include "powercommscada/persistence/mysql/MySqlStatisticsRepository.h"
#include "../infrastructure/EventPersistencePrivate.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QDateTime>
#include <QTimeZone>
#include <limits>
#include <tuple>

namespace powercommscada::persistence::mysql {
namespace {
using namespace statistics;
constexpr qint64 Second = 1000000000, Day = 86400 * Second, Offset = 28800 * Second;
using Rows = QVector<QVariantList>;
QByteArray bytes(const QJsonObject &o) { return QJsonDocument(o).toJson(QJsonDocument::Compact); }
QByteArray sha(QByteArrayView b) { return QCryptographicHash::hash(b, QCryptographicHash::Sha256); }
DbError failure(DbErrorCode code = DbErrorCode::Unavailable, QString diagnostic = QStringLiteral("STATISTICS_STORAGE_FAILED")) {
    return {code, QStringLiteral("设备统计存储操作未确认，请查询原消费回执"), diagnostic, code == DbErrorCode::Unavailable || code == DbErrorCode::Timeout};
}
bool execute(QSqlQuery &q, const QString &sql, const QVariantList &values = {}) {
    if (!q.prepare(sql)) return false;
    for (const auto &v : values) q.addBindValue(v);
    return q.exec();
}
// Identifiers and SQL fragments here are constants owned by this repository.
// Each statement stays bounded even for an entire 4000-signal clock fence.
bool insertRows(QSqlDatabase db, const QString &prefix, const QString &suffix, const Rows &rows) {
    for (qsizetype offset = 0; offset < rows.size(); offset += 128) {
        QStringList groups; QVariantList values;
        for (qsizetype i = offset; i < std::min(offset + 128, rows.size()); ++i) {
            QStringList placeholders;
            for (const auto &v : rows[i]) { placeholders.append("?"); values.append(v); }
            groups.append("(" + placeholders.join(',') + ")");
        }
        QSqlQuery q(db);
        if (!execute(q, prefix + groups.join(',') + suffix, values)) return false;
    }
    return true;
}
bool unsignedNumber(const QJsonValue &v, quint64 *out) {
    bool ok = false; *out = v.toString().toULongLong(&ok);
    return ok && QString::number(*out) == v.toString();
}
bool decodeInterval(const QJsonObject &o, Interval *s) {
    quint64 from, through;
    if (o.size()!=7 || !unsignedNumber(o["fromNanos"], &from) || !unsignedNumber(o["throughNanos"], &through)
        || through > quint64(std::numeric_limits<qint64>::max()) || through <= from
        || !unsignedNumber(o["durationNanos"], &s->durationNanos)
        || !unsignedNumber(o["fromSequence"], &s->fromSequence) || !unsignedNumber(o["throughSequence"], &s->throughSequence)
        || !o["reason"].isString() || o["reason"].toString().size()>128) return false;
    const auto state = o["state"].toString();
    if (state!="active" && state!="inactive" && state!="unknown") return false;
    s->fromNanos=qint64(from); s->throughNanos=qint64(through); s->reason=o["reason"].toString();
    s->state=state=="active"?State::Active:state=="inactive"?State::Inactive:State::Unknown;
    return true;
}
bool add(quint64 &a, quint64 b) { if (a>std::numeric_limits<quint64>::max()-b) return false; a+=b; return true; }
bool merge(Totals &a, const Totals &b) {
    return add(a.activeNanos,b.activeNanos)&&add(a.inactiveNanos,b.inactiveNanos)&&add(a.unknownNanos,b.unknownNanos)
        &&add(a.activations,b.activations)&&add(a.deactivations,b.deactivations);
}
QString dayKey(qint64 ns) { return QDateTime::fromSecsSinceEpoch(ns/Second + 28800, QTimeZone::UTC).date().toString(Qt::ISODate); }
RunRecord run(QSqlQuery &q) {
    return {q.value(0).toString(),q.value(2).toString(),q.value(1).toString(),QByteArray::fromHex(q.value(3).toByteArray()),
        q.value(4).toLongLong(),q.value(5).toULongLong(),QJsonDocument::fromJson(q.value(6).toByteArray()).object(),QJsonDocument::fromJson(q.value(7).toByteArray()).object()};
}
bool validRun(const RunRecord &r) {
    return r.rowVersion && r.enabledFromNanos>=0 && r.planSha256.size()==32 && sha(bytes(r.frozenPlan))==r.planSha256
        && r.frozenPlan["projectId"]==r.projectId && r.frozenPlan["revisionId"]==r.revisionId
        && r.checkpoint["schemaVersion"]==1 && r.checkpoint["consumer"].isObject() && r.checkpoint["tails"].isObject();
}
const QString SelectRun = QStringLiteral("SELECT project_id,run_id,revision_id,plan_sha256,enabled_from_ns,row_version,plan_bytes,checkpoint_bytes FROM equipment_statistics_runs WHERE project_id=? AND run_id=?");
}
class MySqlStatisticsRepository::Impl : public event_storage::Connection {};
MySqlStatisticsRepository::MySqlStatisticsRepository(std::unique_ptr<Impl> impl):m(std::move(impl)) {}
MySqlStatisticsRepository::~MySqlStatisticsRepository()=default;
DbResult<std::unique_ptr<MySqlStatisticsRepository>> MySqlStatisticsRepository::connect(const MySqlProbeConfig &config,QStringView password) {
    using R=DbResult<std::unique_ptr<MySqlStatisticsRepository>>;
    auto impl=std::make_unique<Impl>();
    if(!impl->open(config,password))return R::failure(failure());
    return R::success(std::unique_ptr<MySqlStatisticsRepository>(new MySqlStatisticsRepository(std::move(impl))));
}
DbResult<std::optional<PublishedPlan>> MySqlStatisticsRepository::publishedPumpPlan(
    QStringView project, QStringView revision, QStringView node)
{
    using R = DbResult<std::optional<PublishedPlan>>;
    const auto access = m->owner.verifyAccess(u"published-pump-statistics");
    if (!access) return R::failure(access.error());
    if (!event_storage::id(project) || !event_storage::id(revision) || (!node.isEmpty() && !event_storage::id(node)))
        return R::failure(failure(DbErrorCode::InvalidData));
    QSqlQuery q(m->db);
    const auto requestedNode = node.isEmpty() ? QStringLiteral("") : node.toString();
    if (!execute(q,"SELECT s.run_id,s.enabled_from_ns,s.plan_sha256,s.plan_bytes,t.node_id "
        "FROM projects p JOIN project_revisions r ON r.project_id=p.project_id AND r.revision_id=p.active_revision_id "
        "JOIN project_publication_tasks t ON t.project_id=p.project_id AND t.revision_id=r.revision_id "
        "JOIN project_node_runtime_artifacts a ON a.revision_id=t.revision_id AND a.node_id=t.node_id "
        "AND a.row_version=t.artifact_row_version AND a.source_row_version=t.source_row_version AND a.model_sha256=t.model_sha256 "
        "JOIN equipment_statistics_runs s ON s.project_id=p.project_id AND s.revision_id=r.revision_id "
        "AND s.run_id LIKE 'pump-%' AND s.enabled_from_ns=TIMESTAMPDIFF(MICROSECOND,'1970-01-01 00:00:00',r.updated_at)*1000 "
        "WHERE p.project_id=? AND r.revision_id=? AND p.project_status='active' AND r.revision_status='published' "
        "AND t.task_status='completed' AND t.artifact_format='legacy' AND (?='' OR t.node_id=?) LIMIT 2",
        {project.toString(),revision.toString(),requestedNode,requestedNode})) return R::failure(failure());
    if (!q.next()) return q.lastError().isValid() ? R::failure(failure()) : R::success(std::nullopt);
    PublishedPlan result;
    result.enabledFromNanos = q.value(1).toLongLong();
    const auto bytes = q.value(3).toByteArray();
    if (result.enabledFromNanos <= 0 || bytes.size() > equipment::MaximumEquipmentDirectoryBytes
        || sha(bytes).toHex() != q.value(2).toByteArray()
        || !decodePlan(QJsonDocument::fromJson(bytes).object(),&result.plan)
        || result.plan.projectId != project || result.plan.revisionId != revision
        || result.plan.devices.size() != 1 || result.plan.sources.size() != 1
        || result.plan.devices.first().config.fault || result.plan.sources.first().nodeId != q.value(4).toString()
        || pumpRunId(result.plan,result.enabledFromNanos) != q.value(0).toString() || q.next() || q.lastError().isValid())
        return R::failure(failure(DbErrorCode::InvalidData,QStringLiteral("PUMP_STATISTICS_PUBLICATION_INVALID")));
    return R::success(std::move(result));
}
DbResult<std::optional<RunRecord>> MySqlStatisticsRepository::find(QStringView project,QStringView id) {
    using R=DbResult<std::optional<RunRecord>>;
    auto access=m->owner.verifyAccess(u"statistics-find");if(!access)return R::failure(access.error());
    if(!event_storage::id(project)||!event_storage::id(id))return R::failure(failure(DbErrorCode::InvalidData));
    QSqlQuery q(m->db);if(!execute(q,SelectRun,{project.toString(),id.toString()}))return R::failure(failure());
    if(!q.next())return R::success(std::nullopt);
    auto r=run(q);if(!validRun(r))return R::failure(failure(DbErrorCode::InvalidData));return R::success(std::move(r));
}
DbResult<RunRecord> MySqlStatisticsRepository::begin(const Plan &plan,QString id,qint64 from) {
    using R=DbResult<RunRecord>;
    auto access=m->owner.verifyAccess(u"statistics-begin");if(!access)return R::failure(access.error());
    const auto frozen=planJson(plan);const auto raw=bytes(frozen);
    if(!event_storage::id(id)||!event_storage::id(plan.projectId)||!event_storage::id(plan.revisionId)||from<0
        ||plan.sha256!=sha(raw)||raw.size()>8*1024*1024||plan.sources.size()>MaximumStatisticsPoints)
        return R::failure(failure(DbErrorCode::InvalidData));
    auto old=find(plan.projectId,id);if(!old)return R::failure(old.error());
    if(old.value())return old.value()->planSha256==plan.sha256&&old.value()->enabledFromNanos==from
        ?R::success(*old.value()):R::failure(failure(DbErrorCode::Conflict));
    StatisticsConsumer consumer(plan,from);
    QJsonObject checkpoint{{"schemaVersion",1},{"consumer",consumer.checkpoint()},{"tails",QJsonObject{}}};
    QSqlQuery q(m->db);
    if(!execute(q,"INSERT INTO equipment_statistics_runs(project_id,run_id,revision_id,plan_sha256,enabled_from_ns,row_version,plan_bytes,checkpoint_bytes) VALUES(?,?,?,?,?,1,?,?)",
        {plan.projectId,id,plan.revisionId,QString::fromLatin1(plan.sha256.toHex()),from,raw,bytes(checkpoint)})) {
        // INSERT is the idempotent operation. Resolve a duplicate or an uncertain
        // autocommit against its original identity before returning success.
        auto existing=find(plan.projectId,id);
        if(existing&&existing.value())return existing.value()->planSha256==plan.sha256&&existing.value()->enabledFromNanos==from?R::success(*existing.value()):R::failure(failure(DbErrorCode::Conflict));
        return R::failure(failure(DbErrorCode::CommitResultUnknown));
    }
    return R::success({plan.projectId,plan.revisionId,id,plan.sha256,from,1,frozen,checkpoint});
}
DbResult<bool> MySqlStatisticsRepository::hasInputStream(QStringView project,QStringView id,QStringView node,QStringView stream) {
    auto access=m->owner.verifyAccess(u"statistics-input-stream");
    if(!access)return DbResult<bool>::failure(access.error());
    QSqlQuery q(m->db);
    if(!execute(q,"SELECT 1 FROM equipment_statistics_batches WHERE project_id=? AND run_id=? AND node_id=? AND stream_id=? LIMIT 1",
                {project.toString(),id.toString(),node.toString(),stream.toString()}))
        return DbResult<bool>::failure(failure());
    const bool found=q.next();
    if(q.lastError().isValid())return DbResult<bool>::failure(failure());
    return DbResult<bool>::success(found);
}
DbResult<std::optional<CommitReceipt>> MySqlStatisticsRepository::receipt(QStringView project,QStringView id,QStringView node,QStringView stream,quint64 first) {
    using R=DbResult<std::optional<CommitReceipt>>;
    auto access=m->owner.verifyAccess(u"statistics-receipt");if(!access)return R::failure(access.error());
    if(!event_storage::id(project)||!event_storage::id(id)||!event_storage::id(node)||!event_storage::id(stream)||!first||first>quint64(std::numeric_limits<qint64>::max()))return R::failure(failure(DbErrorCode::InvalidData));
    QSqlQuery q(m->db);
    if(!execute(q,"SELECT next_sequence,result_version,input_sha256,input_bytes FROM equipment_statistics_batches WHERE project_id=? AND run_id=? AND node_id=? AND stream_id=? AND from_sequence=?",
        {project.toString(),id.toString(),node.toString(),stream.toString(),QString::number(first)}))return R::failure(failure());
    if(!q.next())return R::success(std::nullopt);
    auto digest=QByteArray::fromHex(q.value(2).toByteArray());
    if(digest.size()!=32||digest!=sha(q.value(3).toByteArray())||q.value(0).toULongLong()<=first||q.value(1).toULongLong()<2)return R::failure(failure(DbErrorCode::InvalidData));
    return R::success(CommitReceipt{id.toString(),node.toString(),stream.toString(),first,q.value(0).toULongLong(),q.value(1).toULongLong(),digest,true});
}
DbResult<CommitReceipt> MySqlStatisticsRepository::commit(const Plan &plan,QString id,const EvidenceBatch &batch,quint64 expected) {
    using R=DbResult<CommitReceipt>;
    auto access=m->owner.verifyAccess(u"statistics-commit");if(!access)return R::failure(access.error());
    const auto raw=bytes(evidenceBatchJson(batch));EvidenceBatch decoded;
    if(!event_storage::id(id)||!expected||expected>=quint64(std::numeric_limits<qint64>::max())||!decodeEvidenceBatch(raw,&decoded)
        ||decoded.projectId!=plan.projectId||decoded.planSha256!=plan.sha256||sha(bytes(planJson(plan)))!=plan.sha256
        ||decoded.records.last().input.sequence>=quint64(std::numeric_limits<qint64>::max()))return R::failure(failure(DbErrorCode::InvalidData));
    const auto first=decoded.records.first().input.sequence;const auto digest=sha(raw);
    if(!m->db.transaction())return R::failure(failure());
    struct Rollback {QSqlDatabase db;bool committed=false;~Rollback(){if(!committed)db.rollback();}} tx{m->db};
    QSqlQuery q(m->db);
    if(!execute(q,SelectRun+" FOR UPDATE",{plan.projectId,id}))return R::failure(failure());
    if(!q.next())return R::failure(failure(DbErrorCode::NotFound));
    const auto stored=run(q);if(!validRun(stored)||stored.planSha256!=plan.sha256)return R::failure(failure(DbErrorCode::InvalidData));
    auto old=receipt(plan.projectId,id,decoded.nodeId,decoded.streamId,first);if(!old)return R::failure(old.error());
    if(old.value())return old.value()->inputSha256==digest?R::success(*old.value()):R::failure(failure(DbErrorCode::Conflict));
    if(stored.rowVersion!=expected)return R::failure(failure(DbErrorCode::Conflict,"STATISTICS_VERSION_CHANGED"));
    StatisticsConsumer consumer(plan,stored.enabledFromNanos);ConsumerStep step;QString diagnostic;
    if(!consumer.restore(stored.checkpoint["consumer"].toObject(),&diagnostic)||!consumer.apply(decoded,&step,&diagnostic)||step.replayed)
        return R::failure(failure(DbErrorCode::InvalidData,diagnostic));
    auto tails=stored.checkpoint["tails"].toObject();
    QMap<QString,Interval> pending; QMap<QString,Totals> daily;
    Rows edgeRows;
    for(const auto &change:step.changes) {
        const auto key=change.equipmentId+"/"+change.role;
        for(const auto &s:change.step.intervals) {
            if(s.throughNanos-s.fromNanos>qint64(3660)*Day)return R::failure(failure(DbErrorCode::CapacityExceeded,"STATISTICS_DAY_BUDGET"));
            for(qint64 cursor=s.fromNanos;cursor<s.throughNanos;) {
                const auto remaining=Day-((cursor%Day+Offset)%Day);
                const auto end=cursor+std::min(s.throughNanos-cursor,remaining);
                Totals t;if(!aggregate({s},{},cursor,end,&t)||!merge(daily[key+"/"+dayKey(cursor)],t)||!merge(daily[key+"/all"],t))return R::failure(failure(DbErrorCode::CapacityExceeded));
                cursor=end;
            }
            Interval merged=s;
            if(tails.contains(key)) {
                Interval tail;if(!decodeInterval(tails[key].toObject(),&tail)||tail.throughNanos!=s.fromNanos)return R::failure(failure(DbErrorCode::InvalidData,"STATISTICS_INTERVAL_CHAIN"));
                if(tail.state==s.state&&tail.reason==s.reason&&tail.durationNanos==quint64(tail.throughNanos-tail.fromNanos)&&s.durationNanos==quint64(s.throughNanos-s.fromNanos)) {
                    merged.fromNanos=tail.fromNanos;merged.fromSequence=tail.fromSequence;
                    if(!add(merged.durationNanos,tail.durationNanos))return R::failure(failure(DbErrorCode::CapacityExceeded));
                }
            }
            tails[key]=intervalJson(merged);pending[key+"/"+QString::number(merged.fromNanos)]=merged;
        }
        for(const auto &edge:change.step.edges) {
            auto &d=daily[key+"/"+dayKey(edge.utcNanos)], &a=daily[key+"/all"];
            if(!add(edge.active?d.activations:d.deactivations,1)||!add(edge.active?a.activations:a.deactivations,1))return R::failure(failure(DbErrorCode::CapacityExceeded));
            edgeRows.append({plan.projectId,id,change.equipmentId,change.role,decoded.nodeId,decoded.streamId,QString::number(edge.sequence),edge.utcNanos,edge.active?1:0});
        }
        if(daily.size()>150000)return R::failure(failure(DbErrorCode::CapacityExceeded));
    }
    Rows intervalRows,totalRows;
    for(auto i=pending.begin();i!=pending.end();++i) {
        const auto parts=i.key().split('/');const auto &s=i.value();
        intervalRows.append({plan.projectId,id,parts[0],parts[1],s.fromNanos,s.throughNanos,QString::number(s.durationNanos),stateName(s.state),s.reason.isNull()?QStringLiteral(""):s.reason,QString::number(s.fromSequence),QString::number(s.throughSequence)});
    }
    for(auto i=daily.begin();i!=daily.end();++i) {
        const auto parts=i.key().split('/');const auto &t=i.value();
        totalRows.append({plan.projectId,parts[0],parts[1],parts[2],QString::number(t.activeNanos),QString::number(t.inactiveNanos),QString::number(t.unknownNanos),QString::number(t.activations),QString::number(t.deactivations)});
    }
    const QJsonObject checkpoint{{"schemaVersion",1},{"consumer",consumer.checkpoint()},{"tails",tails}};
    const auto checkpointBytes=bytes(checkpoint);if(checkpointBytes.size()>8*1024*1024)return R::failure(failure(DbErrorCode::CapacityExceeded));
    if(!insertRows(m->db,"INSERT INTO equipment_statistics_intervals(project_id,run_id,equipment_id,signal_role,from_ns,through_ns,duration_ns,signal_state,unknown_reason,from_sequence,through_sequence) VALUES ",
        " ON DUPLICATE KEY UPDATE through_ns=VALUES(through_ns),duration_ns=VALUES(duration_ns),through_sequence=VALUES(through_sequence)",intervalRows)
        ||!insertRows(m->db,"INSERT INTO equipment_statistics_edges(project_id,run_id,equipment_id,signal_role,node_id,stream_id,sequence,utc_ns,active) VALUES ","",edgeRows)
        ||!insertRows(m->db,"INSERT INTO equipment_statistics_totals(project_id,equipment_id,signal_role,day_key,active_ns,inactive_ns,unknown_ns,activations,deactivations) VALUES ",
        " ON DUPLICATE KEY UPDATE active_ns=active_ns+VALUES(active_ns),inactive_ns=inactive_ns+VALUES(inactive_ns),unknown_ns=unknown_ns+VALUES(unknown_ns),activations=activations+VALUES(activations),deactivations=deactivations+VALUES(deactivations)",totalRows)
        ||!execute(q,"INSERT INTO equipment_statistics_batches(project_id,run_id,node_id,stream_id,from_sequence,next_sequence,result_version,input_sha256,input_bytes) VALUES(?,?,?,?,?,?,?,?,?)",
        {plan.projectId,id,decoded.nodeId,decoded.streamId,QString::number(first),QString::number(step.nextSequence),QString::number(expected+1),QString::fromLatin1(digest.toHex()),raw})
        ||!execute(q,"UPDATE equipment_statistics_runs SET row_version=?,checkpoint_bytes=? WHERE project_id=? AND run_id=? AND row_version=?",
        {QString::number(expected+1),checkpointBytes,plan.projectId,id,QString::number(expected)})||q.numRowsAffected()!=1)return R::failure(failure());
    if(!m->db.commit())return R::failure(failure(DbErrorCode::CommitResultUnknown));
    tx.committed=true;return R::success({id,decoded.nodeId,decoded.streamId,first,step.nextSequence,expected+1,digest,false});
}
DbResult<QJsonArray> MySqlStatisticsRepository::totals(QStringView project,const QStringList &ids,std::optional<QDate> from,std::optional<QDate> through) {
    using R=DbResult<QJsonArray>;
    auto access=m->owner.verifyAccess(u"statistics-totals");if(!access)return R::failure(access.error());
    if(!event_storage::id(project)||ids.isEmpty()||ids.size()>MaximumStatisticsPage||from.has_value()!=through.has_value()
        ||(from&&(!from->isValid()||!through->isValid()||from->daysTo(*through)<0||from->daysTo(*through)>30)))return R::failure(failure(DbErrorCode::InvalidData));
    QStringList placeholders;QVariantList values{project.toString()};QSet<QString> unique;
    for(const auto &id:ids){if(!event_storage::id(id)||unique.contains(id))return R::failure(failure(DbErrorCode::InvalidData));unique.insert(id);placeholders.append("?");values.append(id);}
    QString sql="SELECT equipment_id,signal_role,CAST(SUM(active_ns) AS CHAR),CAST(SUM(inactive_ns) AS CHAR),CAST(SUM(unknown_ns) AS CHAR),CAST(SUM(activations) AS CHAR),CAST(SUM(deactivations) AS CHAR) FROM equipment_statistics_totals WHERE project_id=? AND equipment_id IN ("+placeholders.join(',')+") AND ";
    if(from){sql+="day_key>=? AND day_key<=?";values.append(from->toString(Qt::ISODate));values.append(through->toString(Qt::ISODate));}else sql+="day_key='all'";
    sql+=" GROUP BY equipment_id,signal_role ORDER BY equipment_id,signal_role";
    QSqlQuery q(m->db);if(!execute(q,sql,values))return R::failure(failure());QJsonArray rows;
    while(q.next()) {
        Totals t;quint64 *fields[]={&t.activeNanos,&t.inactiveNanos,&t.unknownNanos,&t.activations,&t.deactivations};
        for(int i=0;i<5;++i){bool ok=false;*fields[i]=q.value(i+2).toString().toULongLong(&ok);if(!ok)return R::failure(failure(DbErrorCode::CapacityExceeded));}
        quint64 total=t.activeNanos;if(!add(total,t.inactiveNanos)||!add(total,t.unknownNanos))return R::failure(failure(DbErrorCode::CapacityExceeded));
        auto row=t.toJson();row["equipmentId"]=q.value(0).toString();row["role"]=q.value(1).toString();rows.append(row);
    }
    return R::success(rows);
}

DbResult<PumpDay> MySqlStatisticsRepository::pumpDay(const Plan &plan,QStringView runId,QStringView equipmentId,
    qint64 enabledFrom,QDate date,qint64 asOf) {
    using R=DbResult<PumpDay>;
    const auto access=m->owner.verifyAccess(u"pump-day");
    if(!access)return R::failure(access.error());
    const auto device=plan.devices.constFind(equipmentId.toString());
    const auto days=QDate(1970,1,1).daysTo(date);
    if(!date.isValid()||days<0||days>=std::numeric_limits<qint64>::max()/Day||enabledFrom<0||asOf<0
        ||device==plan.devices.cend()||!event_storage::id(runId))return R::failure(failure(DbErrorCode::InvalidData));
    // The query uses the same fixed UTC+08:00 calendar as persisted daily totals.
    const auto midnight=days*Day-Offset;
    PumpDay result;
    result.throughNanos=std::min(midnight+Day,asOf);
    result.fromNanos=std::min(result.throughNanos,std::max(midnight,enabledFrom));
    QSqlQuery q(m->db);
    if(!q.exec("SET TRANSACTION ISOLATION LEVEL REPEATABLE READ")||!m->db.transaction())return R::failure(failure());
    // Read the run, intervals and transitions from the same InnoDB snapshot.
    struct CloseRead { QSqlDatabase &db; ~CloseRead(){db.rollback();} } close{m->db};
    const auto record=find(plan.projectId,runId);
    if(!record)return R::failure(record.error());
    if(!record.value()||record.value()->revisionId!=plan.revisionId||record.value()->planSha256!=plan.sha256
        ||record.value()->enabledFromNanos!=enabledFrom)return R::failure(failure(DbErrorCode::Conflict,"STATISTICS_RUN_MISMATCH"));
    result.resultVersion=record.value()->rowVersion;
    const auto signalKey=device->equipmentId+"/running";
    std::optional<Checkpoint> checkpoint;
    for(const auto &value:record.value()->checkpoint["consumer"].toObject()["signals"].toArray()){
        const auto signal=value.toObject();
        if(signal["key"]!=signalKey)continue;
        Checkpoint state;
        if(checkpoint||signal["pointId"]!=device->runningPointId||!decodeCheckpoint(signal["state"].toObject(),&state)
            ||state.enabledFromNanos!=enabledFrom)return R::failure(failure(DbErrorCode::InvalidData,"STATISTICS_CHECKPOINT_INVALID"));
        checkpoint=state;
    }
    if(!checkpoint)return R::failure(failure(DbErrorCode::InvalidData,"STATISTICS_CHECKPOINT_MISSING"));
    if(checkpoint->started)result.evidenceThroughNanos=checkpoint->lastUtcNanos;
    if(checkpoint->ended){
        result.throughNanos=std::min(result.throughNanos,checkpoint->lastUtcNanos);
        result.fromNanos=std::min(result.fromNanos,result.throughNanos);
    }
    if(result.fromNanos==result.throughNanos)return R::success(result);
    const QVariantList key{plan.projectId,runId.toString(),device->equipmentId};
    const QString selector=" WHERE project_id=? AND run_id=? AND equipment_id=? AND signal_role='running'";
    // Include the latest interval starting before midnight, which may span multiple days.
    const QString intervalSql="SELECT /*+ MAX_EXECUTION_TIME(4000) */ from_ns,through_ns,CAST(duration_ns AS CHAR),"
        "signal_state,unknown_reason FROM equipment_statistics_intervals"+selector+
        " AND from_ns>=COALESCE((SELECT MAX(from_ns) FROM equipment_statistics_intervals"+selector+
        " AND from_ns<=?),?) AND from_ns<? AND through_ns>? ORDER BY from_ns LIMIT 100001";
    if(!execute(q,intervalSql,key+key+QVariantList{result.fromNanos,result.fromNanos,result.throughNanos,result.fromNanos}))
        return R::failure(failure());
    QVector<Interval> intervals;
    qint64 cursor=result.fromNanos;
    const auto addGap=[&](qint64 through,QString reason){
        if(through>cursor)intervals.append({cursor,through,quint64(through-cursor),State::Unknown,std::move(reason),0,0});
        cursor=through;
    };
    qsizetype count=0;
    while(q.next()){
        if(++count>100000)return R::failure(failure(DbErrorCode::CapacityExceeded,"PUMP_DAY_ROW_LIMIT"));
        const qint64 from=q.value(0).toLongLong(),through=q.value(1).toLongLong();
        const auto state=q.value(3).toString();
        bool ok=false;const auto duration=q.value(2).toString().toULongLong(&ok);
        if(!ok||(state!="active"&&state!="inactive"&&state!="unknown")||through>checkpoint->lastUtcNanos)
            return R::failure(failure(DbErrorCode::InvalidData,"STATISTICS_INTERVAL_INVALID"));
        if(from>cursor)addGap(from,QStringLiteral("missingCoverage"));
        intervals.append({from,through,duration,state=="active"?State::Active:state=="inactive"?State::Inactive:State::Unknown,
            q.value(4).toString(),0,0});
        cursor=std::min(through,result.throughNanos);
    }
    if(q.lastError().isValid())return R::failure(failure());
    q.finish();
    if(cursor<result.throughNanos){
        if(cursor<checkpoint->lastUtcNanos)addGap(std::min(checkpoint->lastUtcNanos,result.throughNanos),QStringLiteral("missingCoverage"));
        addGap(result.throughNanos,checkpoint->started?QStringLiteral("awaitingEvidence"):QStringLiteral("awaitingBaseline"));
    }
    if(!aggregate(intervals,{},result.fromNanos,result.throughNanos,&result.running))
        return R::failure(failure(DbErrorCode::InvalidData,"STATISTICS_INTERVAL_INVALID"));
    if(!execute(q,"SELECT /*+ MAX_EXECUTION_TIME(4000) */ active,COUNT(*) FROM equipment_statistics_edges"+selector+
        " AND utc_ns>=? AND utc_ns<? GROUP BY active",key+QVariantList{result.fromNanos,result.throughNanos}))return R::failure(failure());
    while(q.next()){
        if(q.value(0).toBool())result.running.activations=q.value(1).toULongLong();
        else result.running.deactivations=q.value(1).toULongLong();
    }
    if(q.lastError().isValid())return R::failure(failure());
    return R::success(std::move(result));
}
}
