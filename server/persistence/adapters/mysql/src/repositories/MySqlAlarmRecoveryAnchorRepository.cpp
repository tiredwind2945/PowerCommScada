#include "powercommscada/persistence/mysql/MySqlAlarmRecoveryAnchorRepository.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "powercommscada/alarm/AlarmEventRecovery.h"
#include "powercommscada/project/LogicalPoint.h"
#include "powercommscada/project/Channel.h"
#include "powercommscada/integration/forward/EventBatch.h"
#include "../infrastructure/EventPersistencePrivate.h"
#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QDebug>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QSet>
#include <algorithm>
#include <array>
#include <initializer_list>
#include <limits>
#include <optional>
#include <utility>

namespace powercommscada::persistence::mysql {
using namespace event_storage;
namespace {
DbError failure(DbErrorCode c=DbErrorCode::Unavailable,QString diagnostic=QStringLiteral("ALARM_ANCHOR_STORAGE_FAILED")) {
    return {c,QStringLiteral("告警恢复边界持久化操作未确认"),std::move(diagnostic),
        c==DbErrorCode::Unavailable || c==DbErrorCode::Timeout};
}
bool typeMatches(QStringView type,const realtime::TypedValue &v) {
    return (type==u"single_point" && std::holds_alternative<bool>(v))
        || (type==u"double_point" && std::holds_alternative<realtime::DoublePointState>(v))
        || (type==u"analog" && (std::holds_alternative<double>(v)||std::holds_alternative<qint64>(v)))
        || (type==u"counter" && (std::holds_alternative<quint64>(v)||std::holds_alternative<qint64>(v)))
        || (type==u"enumeration" && std::holds_alternative<realtime::EnumerationValue>(v))
        || (type==u"text" && std::holds_alternative<QString>(v));
}
// Report each append once, including the failed phase on early exits. Never
// log an identifier or a database message from this path.
struct AnchorTiming {
    enum Phase { Prepare, Publication, Catalog, Runtime, Header, Points, Checkpoints, Stream, Commit, Done };
    QElapsedTimer clock;
    std::array<qint64, Done> ms{};
    Phase phase = Prepare;
    qint64 previous = 0;
    AnchorTiming() { clock.start(); }
    void begin(Phase next) {
        const auto now = clock.elapsed();
        ms[phase] = now - previous;
        phase = next;
        previous = now;
    }
    ~AnchorTiming() {
        static constexpr const char *stages[] = {"prepare", "publication", "catalog", "runtime",
                                                "header", "points", "checkpoints", "stream", "commit", "done"};
        const auto stage = stages[phase];
        const bool committed = phase == Done;
        if (!committed) begin(Done);
        qInfo() << "ALARM_ANCHOR_TIMING" << "stage" << stage << "total_ms" << previous
                << "prepare_ms" << ms[Prepare] << "publication_ms" << ms[Publication]
                << "catalog_ms" << ms[Catalog] << "runtime_ms" << ms[Runtime]
                << "header_ms" << ms[Header] << "points_ms" << ms[Points]
                << "checkpoints_ms" << ms[Checkpoints] << "stream_ms" << ms[Stream]
                << "commit_ms" << ms[Commit];
    }
};
QHash<QString,QByteArray> rulesByPoint(const QVector<alarm::AlarmRule> &rules) {
    QHash<QString,QJsonArray> groups;
    for (const auto &rule : rules)
        groups[rule.pointId].append(QJsonDocument::fromJson(alarm::encodeAlarmRule(rule)).object());
    QHash<QString,QByteArray> bytes;
    for (auto it = groups.cbegin(); it != groups.cend(); ++it)
        bytes.insert(it.key(), QJsonDocument(it.value()).toJson(QJsonDocument::Compact));
    return bytes;
}
bool readRules(QByteArrayView b,QVector<alarm::AlarmRule> *out) {
    if(b.size()<2 || b.size()>16*1024*1024) return false;
    QJsonParseError parse; const auto d=QJsonDocument::fromJson(b.toByteArray(),&parse);
    if(parse.error!=QJsonParseError::NoError || !d.isArray() || d.array().size()>alarm::MaximumAlarmAnchorRules) return false;
    for(const auto &v:d.array()) { alarm::AlarmRule r; if(!v.isObject() || !alarm::decodeAlarmRule(QJsonDocument(v.toObject()).toJson(QJsonDocument::Compact),&r)) return false; out->append(r); }
    return true;
}
const QString viewSelection=QStringLiteral("SELECT a.ordinal,a.project_id,a.node_id,a.anchor_id,a.config_revision,a.event_stream_id,a.anchor_json,"
    "p.project_id,p.point_id,p.point_bytes,p.rules_json,COALESCE(s.next_sequence,1),COALESCE(c.next_sequence,1),a.anchor_sha256,p.evidence_sha256 "
    "FROM alarm_recovery_anchor_points p JOIN alarm_recovery_anchors a ON a.ordinal=p.anchor_ordinal "
    "LEFT JOIN event_input_streams s ON s.project_id=a.project_id AND s.node_id=a.node_id AND s.stream_id=a.event_stream_id "
    "LEFT JOIN event_consumer_checkpoints c ON c.project_id=a.project_id AND c.node_id=a.node_id AND c.stream_id=a.event_stream_id AND c.consumer_id='alarm-events-v1' ");
DbResult<alarm::AlarmRecoveryAnchorView> readView(QSqlQuery &q,QStringView projectId,QStringView pointId) {
    using R=DbResult<alarm::AlarmRecoveryAnchorView>; alarm::AlarmRecoveryAnchorView v; v.ordinal=q.value(0).toULongLong();
    if(q.value(13).toByteArray()!=QCryptographicHash::hash(q.value(6).toByteArray(),QCryptographicHash::Sha256)
        || q.value(14).toByteArray()!=QCryptographicHash::hash(q.value(9).toByteArray()+q.value(10).toByteArray(),QCryptographicHash::Sha256)
        || !integration::forward_::AlarmRecoveryAnchorCodec::decode(q.value(6).toByteArray(),&v.anchor)
        || v.anchor.identity.projectId!=q.value(1).toString() || v.anchor.identity.nodeId!=q.value(2).toString()
        || v.anchor.anchorId!=q.value(3).toString() || v.anchor.identity.configRevision!=q.value(4).toString()
        || v.anchor.eventStreamId!=q.value(5).toString() || q.value(7).toString()!=projectId || q.value(8).toString()!=pointId
        || v.anchor.identity.projectId!=projectId || !alarm::decodeAlarmAnchorPoint(v.anchor,q.value(9).toByteArray(),&v.point)
        || v.point.pointId!=pointId || !readRules(q.value(10).toByteArray(),&v.pointRules)) return R::failure(failure(DbErrorCode::InvalidData));
    v.receivedNextSequence=q.value(11).toULongLong(); v.consumerNextSequence=q.value(12).toULongLong();
    v.inputStatus=v.receivedNextSequence<v.anchor.eventReplayFrom?alarm::AlarmAnchorInputStatus::Gap
        :v.receivedNextSequence>=v.anchor.eventNextSequence?alarm::AlarmAnchorInputStatus::Covered:alarm::AlarmAnchorInputStatus::Pending;
    if(!alarm::validateAlarmRecoveryAnchorView(v)) return R::failure(failure(DbErrorCode::InvalidData));
    return R::success(std::move(v));
}
QMap<QString,QByteArray> fingerprints(const QVector<alarm::AlarmRule> &rules) {
    QMap<QString,QByteArray> out; for(const auto &r:rules) out.insert(r.ruleId,alarm::alarmRuleFingerprint(r)); return out;
}
bool sameEvidence(const alarm::AlarmRecoveryAnchorView &a,const alarm::AlarmRecoveryAnchorView &b) {
    return a.ordinal==b.ordinal
        && integration::forward_::AlarmRecoveryAnchorCodec::json(a.anchor)==integration::forward_::AlarmRecoveryAnchorCodec::json(b.anchor)
        && alarm::encodeAlarmAnchorPoint(a.anchor,a.point)==alarm::encodeAlarmAnchorPoint(b.anchor,b.point)
        && fingerprints(a.pointRules)==fingerprints(b.pointRules);
}
bool compatiblePair(const alarm::AlarmRecoveryAnchorView &start,const alarm::AlarmRecoveryAnchorView &end) {
    const auto &a=start.anchor,&b=end.anchor;
    return alarm::validateAlarmRecoveryAnchorView(start) && alarm::validateAlarmRecoveryAnchorView(end)
        && start.ordinal<end.ordinal && a.identity.projectId==b.identity.projectId && a.identity.nodeId==b.identity.nodeId
        && a.identity.configRevision==b.identity.configRevision && a.eventStreamId==b.eventStreamId && a.captureId==b.captureId
        && a.eventNextSequence<=b.eventNextSequence && start.point.pointId==end.point.pointId
        && start.point.bindingId==end.point.bindingId && start.point.channelId==end.point.channelId
        && fingerprints(start.pointRules)==fingerprints(end.pointRules);
}
const QString checkpointSelection=QStringLiteral("SELECT checkpoint_id,anchor_ordinal,project_id,node_id,config_revision,point_id,rule_id,rule_fingerprint,runtime_row_version,record_json,record_sha256 FROM alarm_recovery_checkpoints ");
DbResult<alarm::AlarmRecoveryCheckpointRecord> readCheckpoint(QSqlQuery &query) {
    using R=DbResult<alarm::AlarmRecoveryCheckpointRecord>;alarm::AlarmRecoveryCheckpointRecord record;
    const auto bytes=query.value(9).toByteArray();
    if(query.value(10).toByteArray()!=QCryptographicHash::hash(bytes,QCryptographicHash::Sha256)
        ||!alarm::decodeAlarmRecoveryCheckpointRecord(bytes,&record)||alarm::encodeAlarmRecoveryCheckpointRecord(record)!=bytes
        ||record.checkpointId!=query.value(0).toString()||record.anchorOrdinal!=query.value(1).toULongLong()
        ||record.anchor.identity.projectId!=query.value(2).toString()||record.anchor.identity.nodeId!=query.value(3).toString()
        ||record.anchor.identity.configRevision!=query.value(4).toString()||record.runtime.rule.pointId!=query.value(5).toString()
        ||record.runtime.rule.ruleId!=query.value(6).toString()||QString::fromLatin1(alarm::alarmRuleFingerprint(record.runtime.rule))!=query.value(7).toString()
        ||record.runtime.state.rowVersion!=query.value(8).toULongLong())
        return R::failure(failure(DbErrorCode::InvalidData,QStringLiteral("ALARM_RECOVERY_CHECKPOINT_CORRUPT")));
    return R::success(std::move(record));
}
DbResult<QMap<QString,QByteArray>> loadRules(QSqlDatabase &db,const alarm::AlarmRecoveryAnchorRecord &record,
    const QDeadlineTimer &deadline) {
    using R=DbResult<QMap<QString,QByteArray>>; const auto &a=record.anchor;
    QSqlQuery q(db); q.prepare(QStringLiteral("SELECT rule_id,node_id,rule_version,point_id,binding_id,channel_id,conditions_json "
        "FROM project_alarm_rules WHERE revision_id=? AND node_id=? AND enabled=1 ORDER BY rule_id LIMIT %1 FOR UPDATE").arg(alarm::MaximumConfiguredAlarmRules + 1));
    q.addBindValue(a.identity.configRevision); q.addBindValue(a.identity.nodeId);
    if(!q.exec()) return R::failure(sqlError(q.lastError())); QMap<QString,QByteArray> catalog;
    while(q.next()) {
        if(deadline.hasExpired()) return R::failure(failure(DbErrorCode::Timeout));
        if(catalog.size()>=alarm::MaximumAlarmAnchorRules) return R::failure(failure(DbErrorCode::CapacityExceeded));
        QJsonParseError parse; const auto d=QJsonDocument::fromJson(q.value(6).toByteArray(),&parse); auto o=d.object();
        if(parse.error!=QJsonParseError::NoError || !d.isObject()) return R::failure(failure(DbErrorCode::InvalidData));
        for(const auto *f:{"projectId","nodeId","configRevision","ruleId","ruleVersion","pointId","bindingId","channelId"})
            if(o.contains(f)) return R::failure(failure(DbErrorCode::InvalidData));
        o["projectId"]=a.identity.projectId; o["configRevision"]=a.identity.configRevision; o["ruleId"]=q.value(0).toString();
        o["nodeId"]=q.value(1).toString(); o["ruleVersion"]=q.value(2).toString(); o["pointId"]=q.value(3).toString();
        o["bindingId"]=q.value(4).toString(); o["channelId"]=q.value(5).toString(); alarm::AlarmRule r;
        if(!alarm::decodeAlarmRule(QJsonDocument(o).toJson(QJsonDocument::Compact),&r)) return R::failure(failure(DbErrorCode::InvalidData));
        if(r.kind==alarm::AlarmConditionKind::CrossPoint||alarm::connectionAlarm(r))continue;
        catalog.insert(r.ruleId,alarm::alarmRuleFingerprint(r));
    }
    if (q.lastError().isValid()) return R::failure(sqlError(q.lastError()));
    return R::success(std::move(catalog));
}

// Each query uses the complete primary key prefix and selects its last ASCII
// key column first. Compare every returned key in order, not just the count.
// A batch only bounds the result set. The locks live until the anchor commits.
template<class Check>
DbResult<void> lockAndVerify(QSqlDatabase &db, const QDeadlineTimer &deadline,
                            const QString &selection, const QStringList &prefix,
                            const QStringList &keys, const DbError &missing, Check check) {
    constexpr qsizetype Batch = 128;
    using R = DbResult<void>;
    QSqlQuery query(db);
    qsizetype prepared = 0;
    for (qsizetype first = 0; first < keys.size(); first += Batch) {
        if (deadline.hasExpired()) return R::failure(failure(DbErrorCode::Timeout));
        const auto count = std::min(Batch, keys.size() - first);
        if (prepared != count) {
            if (!query.prepare(selection + QStringLiteral("?,").repeated(count - 1)
                               + QStringLiteral("?) ORDER BY 1 FOR UPDATE")))
                return R::failure(sqlError(query.lastError()));
            prepared = count;
        }
        int index = 0;
        for (const auto &key : prefix) query.bindValue(index++, key);
        for (qsizetype i = 0; i < count; ++i) query.bindValue(index++, keys.at(first + i));
        if (!query.exec()) return R::failure(sqlError(query.lastError()));
        qsizetype found = 0;
        while (query.next()) {
            if (deadline.hasExpired()) return R::failure(failure(DbErrorCode::Timeout));
            if (found == count || query.value(0).toString() != keys.at(first + found))
                return R::failure(missing);
            if (const auto error = check(keys.at(first + found), query)) return R::failure(*error);
            ++found;
        }
        if (query.lastError().isValid()) return R::failure(sqlError(query.lastError()));
        if (found != count) return R::failure(missing);
        query.finish();
    }
    return R::success();
}

// Keep one bounded parameter batch per statement. An individual legacy rule
// projection larger than the batching budget is still sent alone as before.
class AnchorInsert {
public:
    AnchorInsert(QSqlDatabase &db, const QDeadlineTimer &deadline, QString statement,
                 QString tuple, int maxRows)
        : m_query(db), m_deadline(deadline), m_statement(std::move(statement)),
          m_tuple(std::move(tuple)), m_maxRows(maxRows) {}
    DbResult<void> append(qsizetype bytes, std::initializer_list<QVariant> values) {
        if (m_rows && (m_rows == m_maxRows || m_bytes + bytes > 4*1024*1024)) {
            const auto result = flush();
            if (!result) return result;
        }
        for (const auto &value : values) m_values.append(value);
        m_bytes += bytes;
        ++m_rows;
        return DbResult<void>::success();
    }
    DbResult<void> flush() {
        using R = DbResult<void>;
        if (!m_rows) return R::success();
        if (m_deadline.hasExpired()) return R::failure(failure(DbErrorCode::Timeout));
        if (m_prepared != m_rows) {
            if (!m_query.prepare(m_statement + (m_tuple + ',').repeated(m_rows - 1) + m_tuple))
                return R::failure(sqlError(m_query.lastError()));
            m_prepared = m_rows;
        }
        int index = 0;
        for (const auto &value : std::as_const(m_values)) m_query.bindValue(index++, value);
        if (!m_query.exec()) return R::failure(sqlError(m_query.lastError()));
        if (m_query.numRowsAffected() != m_rows)
            return R::failure(failure(DbErrorCode::Conflict, QStringLiteral("ALARM_ANCHOR_INSERT_COUNT")));
        m_query.finish();
        m_values.clear();
        m_rows = 0;
        m_bytes = 0;
        return R::success();
    }
private:
    QSqlQuery m_query;
    const QDeadlineTimer &m_deadline;
    const QString m_statement, m_tuple;
    const int m_maxRows;
    QVector<QVariant> m_values;
    int m_rows = 0, m_prepared = 0;
    qsizetype m_bytes = 0;
};
}
class MySqlAlarmRecoveryAnchorRepository::Impl : public Connection {};
MySqlAlarmRecoveryAnchorRepository::MySqlAlarmRecoveryAnchorRepository(std::unique_ptr<Impl> p):m_impl(std::move(p)) {}
MySqlAlarmRecoveryAnchorRepository::~MySqlAlarmRecoveryAnchorRepository()=default;
DbResult<std::unique_ptr<MySqlAlarmRecoveryAnchorRepository>> MySqlAlarmRecoveryAnchorRepository::connect(
    const MySqlProbeConfig &config,QStringView password) {
    using R=DbResult<std::unique_ptr<MySqlAlarmRecoveryAnchorRepository>>;
    auto p=std::make_unique<Impl>(); if(!p->open(config,password)) return R::failure(failure());
    return R::success(std::unique_ptr<MySqlAlarmRecoveryAnchorRepository>(new MySqlAlarmRecoveryAnchorRepository(std::move(p))));
}
DbResult<alarm::AlarmRecoveryAnchorRecord> MySqlAlarmRecoveryAnchorRepository::append(const alarm::AlarmRecoveryAnchorRecord &record) {
    return appendInternal(record,nullptr,{});
}
DbResult<alarm::AlarmRecoveryAnchorRecord> MySqlAlarmRecoveryAnchorRepository::appendWithCheckpoints(
    const alarm::AlarmRecoveryAnchorRecord &record,const QVector<alarm::AlarmRuntimeRecord> &runtime,realtime::UtcInstant capturedTime) {
    return appendInternal(record,&runtime,capturedTime);
}
DbResult<alarm::AlarmRecoveryAnchorRecord> MySqlAlarmRecoveryAnchorRepository::appendInternal(
    const alarm::AlarmRecoveryAnchorRecord &record,const QVector<alarm::AlarmRuntimeRecord> *runtime,realtime::UtcInstant capturedTime) {
    using R=DbResult<alarm::AlarmRecoveryAnchorRecord>;
    const auto access=m_impl->owner.verifyAccess(QStringLiteral("alarm-anchor")); if(!access) return R::failure(access.error());
    AnchorTiming timing;
    const auto bytes=alarm::encodeAlarmRecoveryAnchorRecord(record);
    if(bytes.isEmpty() || record.ordinal || record.snapshot.availability!=realtime::PartitionAvailability::Current)
        return R::failure(failure(DbErrorCode::InvalidData,QStringLiteral("ALARM_ANCHOR_RECORD_INVALID")));
    const auto &a=record.anchor; const auto hash=QCryptographicHash::hash(bytes,QCryptographicHash::Sha256);
    // Keep the full binding catalog separate from the index of real observations.
    // Sort before taking any locks. Ordering the projection by its clustered key
    // also avoids inserting in a different random QHash order on each restart.
    const auto &snapshot = record.snapshot;
    QStringList pointIds = snapshot.coverage ? snapshot.coverage->entries.keys() : snapshot.points.keys();
    pointIds.sort(Qt::CaseSensitive);
    QSet<QString> channels;
    QStringList indexedPoints;
    for (const auto &id : std::as_const(pointIds)) {
        if (snapshot.coverage) {
            const auto &entry = snapshot.coverage->entries.constFind(id).value();
            channels.insert(entry.binding.channelId);
            if (entry.availability != realtime::PointAvailability::Current) continue;
        } else {
            channels.insert(snapshot.points.constFind(id)->channelId);
        }
        if (snapshot.points.contains(id)) indexedPoints.append(id);
    }
    QStringList channelIds = channels.values();
    channelIds.sort(Qt::CaseSensitive);
    const auto pointRules = rulesByPoint(record.rules);
    const auto expected = fingerprints(record.rules);
    const auto header=QJsonDocument(integration::forward_::AlarmRecoveryAnchorCodec::json(a)).toJson(QJsonDocument::Compact);
    QMap<QString,alarm::AlarmRuntimeRecord> captures;
    if(runtime) {
        if(capturedTime.nanos>=1000000000||runtime->size()!=record.rules.size()||runtime->size()>alarm::MaximumAlarmRecoveryCheckpoints)
            return R::failure(failure(DbErrorCode::InvalidData,QStringLiteral("ALARM_RECOVERY_CHECKPOINT_SET_INVALID")));
        for(const auto &state:*runtime) {
            alarm::AlarmRecoveryCheckpointRecord candidate{1,alarm::alarmRecoveryCheckpointId(a,state),a,capturedTime,state};
            if(captures.contains(state.rule.ruleId)||!alarm::validateAlarmRecoveryCheckpointRecord(candidate)
                ||expected.value(state.rule.ruleId)!=alarm::alarmRuleFingerprint(state.rule)
                ||!alarm::alarmRecoveryCheckpointMatchesSnapshot(candidate,record.snapshot))
                return R::failure(failure(DbErrorCode::InvalidData,QStringLiteral("ALARM_RECOVERY_CHECKPOINT_EVIDENCE_INVALID")));
            captures.insert(state.rule.ruleId,state);
        }
    }
    timing.begin(AnchorTiming::Publication);
    QDeadlineTimer deadline(10000); auto &db=m_impl->db;
    if(!db.transaction()) return R::failure(failure());
    auto fail=[&](DbError e){db.rollback();return R::failure(std::move(e));};
    // Pin the active project through commit without blocking the parent-row
    // foreign-key checks of concurrent calculated history inserts. The
    // revision lock below still serializes anchors for this publication.
    QSqlQuery project(db); project.prepare(QStringLiteral("SELECT active_revision_id,project_status FROM projects WHERE project_id=? FOR SHARE"));
    project.addBindValue(a.identity.projectId); if(!project.exec()) return fail(sqlError(project.lastError()));
    if(!project.next() || project.value(0).toString()!=a.identity.configRevision || project.value(1).toString()!=u"active")
        return fail(failure(DbErrorCode::Conflict,QStringLiteral("ALARM_ANCHOR_ACTIVE_REVISION_CHANGED"))); project.finish();
    QSqlQuery revision(db); revision.prepare(QStringLiteral("SELECT project_id,revision_status FROM project_revisions WHERE revision_id=? FOR UPDATE"));
    revision.addBindValue(a.identity.configRevision); if(!revision.exec()) return fail(sqlError(revision.lastError()));
    if(!revision.next() || revision.value(0).toString()!=a.identity.projectId || revision.value(1).toString()!=u"published")
        return fail(failure(DbErrorCode::Conflict,QStringLiteral("ALARM_ANCHOR_REVISION_NOT_PUBLISHED"))); revision.finish();
    // Lock in revision, channel, point, rule, runtime order. Each channel
    // setting is decoded once, with its row locked for all bound point checks.
    timing.begin(AnchorTiming::Catalog);
    const auto absent = failure(DbErrorCode::InvalidData, QStringLiteral("ALARM_ANCHOR_POINT_NOT_PUBLISHED"));
    const auto invalidSource = failure(DbErrorCode::InvalidData, QStringLiteral("ALARM_ANCHOR_POINT_SOURCE_INVALID"));
    const auto channelProof = lockAndVerify(db, deadline, QStringLiteral(
        "SELECT channel_id,node_id,enabled,channel_role,protocol_id,protocol_config "
        "FROM project_channels WHERE revision_id=? AND channel_id IN ("),
        {a.identity.configRevision}, channelIds, absent,
        [&](const QString &, const QSqlQuery &q) -> std::optional<DbError> {
            project::Iec104ClientSettings settings;
            if (q.value(1).toString() != a.identity.nodeId || q.value(2).toInt() != 1
                || (q.value(3).toString() != u"acquisition" && q.value(3).toString() != u"bidirectional")
                || q.value(4).toString() != u"iec104"
                || !project::decodeIec104ClientSettings(q.value(5).toString().toUtf8(), &settings))
                return invalidSource;
            return {};
        });
    if (!channelProof) return fail(channelProof.error());
    const auto pointProof = lockAndVerify(db, deadline, QStringLiteral(
        "SELECT point_id,point_type,iec104_inputs FROM logical_points WHERE revision_id=? AND point_id IN ("),
        {a.identity.configRevision}, pointIds, absent,
        [&](const QString &id, const QSqlQuery &q) -> std::optional<DbError> {
            const auto selected = snapshot.points.constFind(id);
            const auto *covered = snapshot.coverage ? &snapshot.coverage->entries.constFind(id).value() : nullptr;
            const auto &bindingId = covered ? covered->binding.bindingId : selected->bindingId;
            const auto &channelId = covered ? covered->binding.channelId : selected->channelId;
            QVector<project::Iec104InputBinding> bindings;
            if ((selected != snapshot.points.cend() && !typeMatches(q.value(1).toString(), selected->value))
                || !project::decodeIec104InputBindings(q.value(2).toString().toUtf8(), &bindings))
                return invalidSource;
            bool bound = false;
            for (const auto &b : bindings) {
                if (!b.enabled || b.bindingId != bindingId || b.channelId != channelId) continue;
                if (covered) {
                    const auto kind=(b.typeId==1||b.typeId==30)?QStringLiteral("singlePoint")
                        :(b.typeId==3||b.typeId==31)?QStringLiteral("doublePoint")
                        :(b.typeId==11||b.typeId==35||b.typeId==15||b.typeId==37)?QStringLiteral("int64"):QStringLiteral("float64");
                    if (covered->binding.sourceProtocol!=u"iec104" || covered->binding.typeId!=b.typeId || covered->binding.valueKind!=kind)
                        return failure(DbErrorCode::InvalidData, QStringLiteral("ALARM_ANCHOR_CATALOG_SOURCE_INVALID"));
                }
                bound = true;
            }
            if (!bound) return failure(DbErrorCode::InvalidData, QStringLiteral("ALARM_ANCHOR_BINDING_INVALID"));
            return {};
        });
    if (!pointProof) return fail(pointProof.error());
    const auto catalog=loadRules(db,record,deadline); if(!catalog) return fail(catalog.error());
    if(catalog.value()!=expected) return fail(failure(DbErrorCode::Conflict,QStringLiteral("ALARM_ANCHOR_RULE_CATALOG_CHANGED")));
    // A frozen FIFO candidate must match every committed state, byte for byte.
    timing.begin(AnchorTiming::Runtime);
    const auto changed = failure(DbErrorCode::Conflict, QStringLiteral("ALARM_RECOVERY_CHECKPOINT_RUNTIME_CHANGED"));
    const auto stateProof = lockAndVerify(db, deadline, QStringLiteral(
        "SELECT rule_id,row_version,state_json FROM alarm_runtime_states "
        "WHERE project_id=? AND config_revision=? AND rule_id IN ("),
        {a.identity.projectId, a.identity.configRevision}, captures.keys(), changed,
        [&](const QString &id, const QSqlQuery &q) -> std::optional<DbError> {
            const auto &state = captures.constFind(id).value();
            if (q.value(1).toULongLong() != state.state.rowVersion
                || q.value(2).toByteArray() != alarm::encodeAlarmRuntimeRecord(state)) return changed;
            return {};
        });
    if (!stateProof) return fail(stateProof.error());
    timing.begin(AnchorTiming::Header);
    QSqlQuery old(db); old.prepare(QStringLiteral("SELECT ordinal,record_sha256,record_bytes,anchor_json,anchor_sha256 FROM alarm_recovery_anchors "
        "WHERE project_id=? AND node_id=? AND anchor_id=? FOR UPDATE"));
    old.addBindValue(a.identity.projectId); old.addBindValue(a.identity.nodeId); old.addBindValue(a.anchorId);
    if(!old.exec()) return fail(sqlError(old.lastError()));
    quint64 ordinal=0; const bool retry=old.next();
    if(retry) {
        ordinal=old.value(0).toULongLong();
        if(!ordinal || old.value(1).toByteArray()!=hash || old.value(2).toByteArray()!=bytes || old.value(3).toByteArray()!=header
            || old.value(4).toByteArray()!=QCryptographicHash::hash(header,QCryptographicHash::Sha256))
            return fail(failure(DbErrorCode::Conflict,QStringLiteral("ALARM_ANCHOR_ID_REUSE"))); old.finish();
        timing.begin(AnchorTiming::Points);
        QSqlQuery children(db); children.prepare(QStringLiteral("SELECT project_id,point_id,point_bytes,rules_json,evidence_sha256 FROM alarm_recovery_anchor_points WHERE anchor_ordinal=? ORDER BY point_id FOR UPDATE"));
        children.addBindValue(QString::number(ordinal)); if(!children.exec()) return fail(sqlError(children.lastError())); qsizetype count=0;
        while(children.next()) {
            if(deadline.hasExpired()) return fail(failure(DbErrorCode::Timeout));
            const auto pointId=children.value(1).toString();
            if(count>=indexedPoints.size() || children.value(0).toString()!=a.identity.projectId || indexedPoints.at(count++)!=pointId
                || children.value(2).toByteArray()!=alarm::encodeAlarmAnchorPoint(a,snapshot.points.constFind(pointId).value())
                || children.value(3).toByteArray()!=pointRules.value(pointId,QByteArrayLiteral("[]"))
                || children.value(4).toByteArray()!=QCryptographicHash::hash(children.value(2).toByteArray()+children.value(3).toByteArray(),QCryptographicHash::Sha256)) return fail(failure(DbErrorCode::InvalidData));
        }
        if(children.lastError().isValid()) return fail(sqlError(children.lastError()));
        if(count!=indexedPoints.size()) return fail(failure(DbErrorCode::InvalidData));
    } else {
        old.finish(); QSqlQuery insert(db); insert.prepare(QStringLiteral("INSERT INTO alarm_recovery_anchors "
            "(project_id,node_id,anchor_id,config_revision,event_stream_id,anchor_json,anchor_sha256,record_bytes,record_sha256) VALUES (?,?,?,?,?,?,?,?,?)"));
        insert.addBindValue(a.identity.projectId); insert.addBindValue(a.identity.nodeId); insert.addBindValue(a.anchorId);
        insert.addBindValue(a.identity.configRevision); insert.addBindValue(a.eventStreamId); insert.addBindValue(header);
        insert.addBindValue(QCryptographicHash::hash(header,QCryptographicHash::Sha256)); insert.addBindValue(bytes); insert.addBindValue(hash);
        if(!insert.exec()) return fail(sqlError(insert.lastError())); ordinal=insert.lastInsertId().toULongLong();
        if(!ordinal) return fail(failure(DbErrorCode::Internal));
        timing.begin(AnchorTiming::Points);
        AnchorInsert points(db, deadline, QStringLiteral("INSERT INTO alarm_recovery_anchor_points "
            "(anchor_ordinal,project_id,point_id,point_bytes,rules_json,evidence_sha256) VALUES "),
            QStringLiteral("(?,?,?,?,?,?)"), 256);
        for (const auto &id : std::as_const(indexedPoints)) {
            if (deadline.hasExpired()) return fail(failure(DbErrorCode::Timeout));
            const auto pointBytes = alarm::encodeAlarmAnchorPoint(a, snapshot.points.constFind(id).value());
            const auto ruleBytes = pointRules.value(id, QByteArrayLiteral("[]"));
            if (pointBytes.isEmpty()) return fail(failure(DbErrorCode::InvalidData));
            const auto appended = points.append(pointBytes.size() + ruleBytes.size() + 512,
                {QString::number(ordinal), a.identity.projectId, id, pointBytes, ruleBytes,
                 QCryptographicHash::hash(pointBytes + ruleBytes, QCryptographicHash::Sha256)});
            if (!appended) return fail(appended.error());
        }
        const auto flushed = points.flush();
        if (!flushed) return fail(flushed.error());
    }
    timing.begin(AnchorTiming::Checkpoints);
    if(runtime) {
        if(retry) {
            QSqlQuery existing(db);existing.prepare(checkpointSelection+QStringLiteral("WHERE anchor_ordinal=? ORDER BY rule_id FOR UPDATE"));
            existing.addBindValue(QString::number(ordinal));if(!existing.exec())return fail(sqlError(existing.lastError()));qsizetype count=0;
            while(existing.next()) {
                if(deadline.hasExpired())return fail(failure(DbErrorCode::Timeout));
                const auto stored=readCheckpoint(existing);if(!stored)return fail(stored.error());
                const auto selected=captures.constFind(stored.value().runtime.rule.ruleId);
                if(++count>captures.size()||selected==captures.cend())return fail(failure(DbErrorCode::Conflict,QStringLiteral("ALARM_RECOVERY_CHECKPOINT_SET_CHANGED")));
                const alarm::AlarmRecoveryCheckpointRecord candidate{ordinal,alarm::alarmRecoveryCheckpointId(a,selected.value()),a,stored.value().capturedTime,selected.value()};
                if(alarm::encodeAlarmRecoveryCheckpointRecord(candidate)!=alarm::encodeAlarmRecoveryCheckpointRecord(stored.value()))
                    return fail(failure(DbErrorCode::Conflict,QStringLiteral("ALARM_RECOVERY_CHECKPOINT_ID_REUSE")));
            }
            // An old anchor without frozen states is immutable: never backfill
            // it from current rows, even if the point values happen to match.
            if(existing.lastError().isValid())return fail(sqlError(existing.lastError()));
            if(count!=captures.size())return fail(failure(DbErrorCode::Conflict,QStringLiteral("ALARM_RECOVERY_CHECKPOINT_NOT_CAPTURED")));
        } else {
            AnchorInsert checkpoints(db, deadline, QStringLiteral("INSERT INTO alarm_recovery_checkpoints "
                "(checkpoint_id,anchor_ordinal,project_id,node_id,config_revision,point_id,rule_id,rule_fingerprint,"
                "runtime_row_version,record_json,record_sha256) VALUES "), QStringLiteral("(?,?,?,?,?,?,?,?,?,?,?)"), 32);
            for (const auto &state : captures) {
                if (deadline.hasExpired()) return fail(failure(DbErrorCode::Timeout));
                const alarm::AlarmRecoveryCheckpointRecord checkpoint{ordinal, alarm::alarmRecoveryCheckpointId(a,state), a, capturedTime, state};
                const auto encoded = alarm::encodeAlarmRecoveryCheckpointRecord(checkpoint);
                if (encoded.isEmpty()) return fail(failure(DbErrorCode::InvalidData));
                const auto appended = checkpoints.append(encoded.size() + 1024,
                    {checkpoint.checkpointId, QString::number(ordinal), a.identity.projectId, a.identity.nodeId,
                     a.identity.configRevision, state.rule.pointId, state.rule.ruleId, QString::fromLatin1(expected.value(state.rule.ruleId)),
                     QString::number(state.state.rowVersion), encoded, QCryptographicHash::hash(encoded,QCryptographicHash::Sha256)});
                if (!appended) return fail(appended.error());
            }
            const auto flushed = checkpoints.flush();
            if (!flushed) return fail(flushed.error());
        }
    }
    timing.begin(AnchorTiming::Stream);
    // A never-used SOE stream starts at 1. Do not fabricate received input up
    // to replayFrom; the query explicitly reports any missing retained prefix.
    QSqlQuery stream(db); stream.prepare(QStringLiteral("INSERT INTO event_input_streams (project_id,node_id,stream_id,next_sequence,checkpoint_id) "
        "VALUES (?,?,?,1,?) ON DUPLICATE KEY UPDATE project_id=VALUES(project_id)"));
    stream.addBindValue(a.identity.projectId); stream.addBindValue(a.identity.nodeId); stream.addBindValue(a.eventStreamId);
    stream.addBindValue(QString::fromLatin1(hash.toHex())); if(!stream.exec()) return fail(sqlError(stream.lastError()));
    if(deadline.hasExpired()) return fail(failure(DbErrorCode::Timeout));
    timing.begin(AnchorTiming::Commit);
    if(!db.commit()){db.rollback();return R::failure(failure(DbErrorCode::CommitResultUnknown));}
    timing.begin(AnchorTiming::Done);
    auto persisted=record; persisted.ordinal=ordinal; persisted.snapshot.availability=realtime::PartitionAvailability::Stale;
    return R::success(std::move(persisted));
}
DbResult<QVector<alarm::AlarmRecoveryAnchorView>> MySqlAlarmRecoveryAnchorRepository::query(
    QStringView projectId,QStringView pointId,qsizetype limit,quint64 afterOrdinal) {
    using R=DbResult<QVector<alarm::AlarmRecoveryAnchorView>>;
    const auto access=m_impl->owner.verifyAccess(QStringLiteral("alarm-anchor")); if(!access) return R::failure(access.error());
    if(!id(projectId)||!id(pointId)||limit<1||limit>100||afterOrdinal==std::numeric_limits<quint64>::max()) return R::failure(failure(DbErrorCode::InvalidData));
    QSqlQuery q(m_impl->db); q.prepare(viewSelection+QStringLiteral(
        "WHERE p.project_id=? AND p.point_id=? AND p.anchor_ordinal>? ORDER BY p.anchor_ordinal LIMIT ?"));
    q.addBindValue(projectId.toString()); q.addBindValue(pointId.toString()); q.addBindValue(QString::number(afterOrdinal)); q.addBindValue(int(limit));
    if(!q.exec()) return R::failure(sqlError(q.lastError())); QVector<alarm::AlarmRecoveryAnchorView> rows; QDeadlineTimer deadline(10000);
    while(q.next()) {
        if(deadline.hasExpired()) return R::failure(failure(DbErrorCode::Timeout));
        auto view=readView(q,projectId,pointId); if(!view) return R::failure(view.error()); rows.append(view.takeValue());
    }
    return R::success(std::move(rows));
}
DbResult<std::optional<alarm::AlarmRecoveryAnchorView>> MySqlAlarmRecoveryAnchorRepository::find(
    QStringView projectId,QStringView pointId,quint64 ordinal) {
    using R=DbResult<std::optional<alarm::AlarmRecoveryAnchorView>>;
    const auto access=m_impl->owner.verifyAccess(QStringLiteral("alarm-anchor")); if(!access) return R::failure(access.error());
    if(!id(projectId)||!id(pointId)||!ordinal||ordinal==std::numeric_limits<quint64>::max()) return R::failure(failure(DbErrorCode::InvalidData));
    QDeadlineTimer deadline(10000); QSqlQuery q(m_impl->db);
    q.prepare(viewSelection+QStringLiteral("WHERE p.project_id=? AND p.point_id=? AND p.anchor_ordinal=? LIMIT 1"));
    q.addBindValue(projectId.toString()); q.addBindValue(pointId.toString()); q.addBindValue(QString::number(ordinal));
    if(!q.exec()) return R::failure(sqlError(q.lastError()));
    if(deadline.hasExpired()) return R::failure(failure(DbErrorCode::Timeout));
    if(!q.next()) return R::success(std::nullopt);
    auto view=readView(q,projectId,pointId); if(!view) return R::failure(view.error());
    if(view.value().ordinal!=ordinal) return R::failure(failure(DbErrorCode::InvalidData));
    return R::success(view.takeValue());
}
DbResult<QVector<alarm::AlarmRecoveryCheckpointRecord>> MySqlAlarmRecoveryAnchorRepository::checkpoints(
    QStringView projectId,QStringView pointId,quint64 ordinal) {
    using R=DbResult<QVector<alarm::AlarmRecoveryCheckpointRecord>>;
    const auto access=m_impl->owner.verifyAccess(QStringLiteral("alarm-anchor"));if(!access)return R::failure(access.error());
    if(!id(projectId)||!id(pointId)||!ordinal||ordinal==std::numeric_limits<quint64>::max())return R::failure(failure(DbErrorCode::InvalidData));
    auto &db=m_impl->db;QDeadlineTimer deadline(10000);
    if(!db.transaction())return R::failure(failure());
    const auto fail=[&](DbError error){db.rollback();return R::failure(std::move(error));};
    const auto selected=find(projectId,pointId,ordinal);if(!selected)return fail(selected.error());
    QVector<alarm::AlarmRecoveryCheckpointRecord> records;
    if(selected.value()) {
        QSqlQuery query(db);query.prepare(checkpointSelection+QStringLiteral("WHERE project_id=? AND point_id=? AND anchor_ordinal=? ORDER BY rule_id LIMIT %1").arg(alarm::MaximumConfiguredAlarmRules + 1));
        query.addBindValue(projectId.toString());query.addBindValue(pointId.toString());query.addBindValue(QString::number(ordinal));
        if(!query.exec())return fail(sqlError(query.lastError()));QMap<QString,QByteArray> actual;
        while(query.next()) {
            if(deadline.hasExpired())return fail(failure(DbErrorCode::Timeout));
            if(records.size()>=alarm::MaximumAlarmRecoveryCheckpoints)return fail(failure(DbErrorCode::CapacityExceeded));
            auto checkpoint=readCheckpoint(query);if(!checkpoint)return fail(checkpoint.error());
            if(!alarm::validateAlarmRecoveryCheckpointRecord(checkpoint.value(),*selected.value())
                ||actual.contains(checkpoint.value().runtime.rule.ruleId))return fail(failure(DbErrorCode::InvalidData));
            actual.insert(checkpoint.value().runtime.rule.ruleId,alarm::alarmRuleFingerprint(checkpoint.value().runtime.rule));
            records.append(checkpoint.takeValue());
        }
        if(query.lastError().isValid())return fail(sqlError(query.lastError()));query.finish();
        // Entirely absent legacy evidence stays absent. A partial saved set is
        // corruption, rather than permission to obtain newer runtime rows.
        if(!records.isEmpty()&&actual!=fingerprints(selected.value()->pointRules))return fail(failure(DbErrorCode::InvalidData));
    }
    if(deadline.hasExpired())return fail(failure(DbErrorCode::Timeout));
    if(!db.commit())return fail(failure());return R::success(std::move(records));
}
DbResult<QJsonArray> MySqlAlarmRecoveryAnchorRepository::replayInputs(
    const alarm::AlarmRecoveryAnchorView &start,const alarm::AlarmRecoveryAnchorView &end) {
    using R=DbResult<QJsonArray>;
    constexpr qsizetype MaximumReplayInputs=1000,MaximumReplayInputBytes=8*1024*1024;
    const auto access=m_impl->owner.verifyAccess(QStringLiteral("alarm-anchor")); if(!access) return R::failure(access.error());
    if(!alarm::validateAlarmRecoveryAnchorView(start)||!alarm::validateAlarmRecoveryAnchorView(end))
        return R::failure(failure(DbErrorCode::InvalidData,QStringLiteral("ALARM_ANCHOR_REPLAY_EVIDENCE_INVALID")));
    if(!compatiblePair(start,end)) return R::failure(failure(DbErrorCode::Conflict,QStringLiteral("ALARM_ANCHOR_REPLAY_CONTEXT_INVALID")));
    const auto first=start.anchor.eventNextSequence,last=end.anchor.eventNextSequence;
    if(last-first>quint64(MaximumReplayInputs)) return R::failure(failure(DbErrorCode::CapacityExceeded,QStringLiteral("ALARM_ANCHOR_REPLAY_LIMIT")));
    auto &db=m_impl->db; QDeadlineTimer deadline(10000);
    if(!db.transaction()) return R::failure(failure());
    const auto fail=[&](DbError e){db.rollback();return R::failure(std::move(e));};
    // The views supplied by a caller are selectors, never substitute evidence.
    // Re-read each target-scoped immutable header/point/rule projection in the
    // same read transaction. Ingress may have advanced its separate watermarks.
    const auto storedStart=find(start.anchor.identity.projectId,start.point.pointId,start.ordinal);
    if(!storedStart) return fail(storedStart.error());
    if(deadline.hasExpired()) return fail(failure(DbErrorCode::Timeout));
    const auto storedEnd=find(end.anchor.identity.projectId,end.point.pointId,end.ordinal);
    if(!storedEnd) return fail(storedEnd.error());
    if(deadline.hasExpired()) return fail(failure(DbErrorCode::Timeout));
    if(!storedStart.value()||!storedEnd.value()) return fail(failure(DbErrorCode::NotFound));
    if(!sameEvidence(start,*storedStart.value())||!sameEvidence(end,*storedEnd.value()))
        return fail(failure(DbErrorCode::Conflict,QStringLiteral("ALARM_ANCHOR_REPLAY_EVIDENCE_CHANGED")));
    QSqlQuery q(db); q.prepare(QStringLiteral("SELECT sequence,event_id,event_bytes FROM event_inputs "
        "WHERE project_id=? AND node_id=? AND stream_id=? AND sequence>=? AND sequence<? ORDER BY sequence LIMIT 1001"));
    q.addBindValue(start.anchor.identity.projectId); q.addBindValue(start.anchor.identity.nodeId); q.addBindValue(start.anchor.eventStreamId);
    q.addBindValue(QString::number(first)); q.addBindValue(QString::number(last));
    if(!q.exec()) return fail(sqlError(q.lastError())); QJsonArray rows; qsizetype bytes=0;
    while(q.next()) {
        if(deadline.hasExpired()) return fail(failure(DbErrorCode::Timeout));
        const auto raw=q.value(2).toByteArray(); bytes+=raw.size();
        if(rows.size()>=MaximumReplayInputs||bytes>MaximumReplayInputBytes) return fail(failure(DbErrorCode::CapacityExceeded,QStringLiteral("ALARM_ANCHOR_REPLAY_LIMIT")));
        QJsonParseError parse; const auto doc=QJsonDocument::fromJson(raw,&parse); integration::forward_::ForwardEvent event;
        if(parse.error!=QJsonParseError::NoError||!doc.isObject()||!integration::forward_::EventBatchCodec::decodeEvent(doc.object(),&event)
            ||event.sequence!=q.value(0).toULongLong()||event.eventId!=q.value(1).toString()) return fail(failure(DbErrorCode::InvalidData));
        // Keep other-point inputs private so the pure reducer can prove global
        // stream continuity before projecting only the authorized target point.
        rows.append(doc.object());
    }
    if(q.lastError().isValid()) return fail(sqlError(q.lastError()));
    q.finish(); if(deadline.hasExpired()) return fail(failure(DbErrorCode::Timeout));
    if(!db.commit()) return fail(failure()); return R::success(std::move(rows));
}
} // namespace powercommscada::persistence::mysql
