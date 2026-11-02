#include "powercommscada/persistence/mysql/MySqlAlarmRecoveryRepository.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "powercommscada/integration/forward/EventBatch.h"
#include "../infrastructure/EventPersistencePrivate.h"
#include "../infrastructure/RetentionTaskPrivate.h"

#include <QDeadlineTimer>
#include <QJsonDocument>
#include <QMap>
#include <QSet>
#include <limits>

namespace powercommscada::persistence::mysql {
using namespace event_storage;
namespace {
QString kind(const alarm::AlarmRecoveryRecord &r) {
    return r.kind == alarm::AlarmRecoveryRecordKind::Transition ? QStringLiteral("transition") : QStringLiteral("gap");
}
QString fingerprint(const alarm::AlarmRecoveryRecord &r) {
    return r.rule ? QString::fromLatin1(alarm::alarmRuleFingerprint(*r.rule)) : QString{};
}
bool sameEvidence(const alarm::AlarmRecoveryRecord &a, const alarm::AlarmRecoveryRecord &b) {
    // A backup replays stable source evidence at a later processing time. Keep
    // the original immutable row; every other field must still match exactly.
    auto left = alarm::encodeAlarmRecoveryRecordJson(a), right = alarm::encodeAlarmRecoveryRecordJson(b);
    left.remove("processedTime"); right.remove("processedTime"); return left == right;
}
const QString selection = QStringLiteral("SELECT ordinal,record_id,project_id,node_id,stream_id,sequence,"
    "config_revision,point_id,record_kind,rule_id,rule_fingerprint,record_json FROM alarm_recovery_records ");
DbResult<alarm::AlarmRecoveryStoredRecord> readRecord(QSqlQuery &q) {
    alarm::AlarmRecoveryStoredRecord stored;
    bool ordinalOk = false, sequenceOk = false;
    stored.ordinal = q.value(0).toString().toULongLong(&ordinalOk);
    const auto sequence = q.value(5).toString().toULongLong(&sequenceOk);
    auto &r = stored.record;
    if (!ordinalOk || !stored.ordinal || !sequenceOk || !sequence
        || !alarm::decodeAlarmRecoveryRecord(q.value(11).toByteArray(), &r)
        || r.recordId != q.value(1).toString() || r.stream.projectId != q.value(2).toString()
        || r.stream.nodeId != q.value(3).toString() || r.stream.streamId != q.value(4).toString()
        || r.sequence != sequence || r.configRevision != q.value(6).toString()
        || r.pointId != q.value(7).toString() || kind(r) != q.value(8).toString()
        || (r.rule ? (q.value(9).isNull() || q.value(10).isNull()
            || r.ruleId != q.value(9).toString() || fingerprint(r) != q.value(10).toString())
            : (!q.value(9).isNull() || !q.value(10).isNull())))
        return DbResult<alarm::AlarmRecoveryStoredRecord>::failure(error(DbErrorCode::InvalidData));
    return DbResult<alarm::AlarmRecoveryStoredRecord>::success(std::move(stored));
}
bool sameStream(const event::EventStreamId &a, const event::EventStreamId &b) {
    return a.projectId == b.projectId && a.nodeId == b.nodeId && a.streamId == b.streamId;
}
DbResult<std::optional<QVector<alarm::AlarmRule>>> loadRules(QSqlDatabase &db,
    QStringView project, QStringView revisionId, QStringView node, const QDeadlineTimer &deadline) {
    using R = DbResult<std::optional<QVector<alarm::AlarmRule>>>;
    if (deadline.hasExpired()) return R::failure(error(DbErrorCode::Timeout));
    QSqlQuery revision(db);
    revision.prepare(QStringLiteral("SELECT project_id,revision_status FROM project_revisions WHERE revision_id=? FOR UPDATE"));
    revision.addBindValue(revisionId.toString());
    if (!revision.exec()) return R::failure(sqlError(revision.lastError()));
    const bool published = revision.next() && revision.value(0).toString() == project
        && revision.value(1).toString() == "published";
    revision.finish();
    if (!published) return R::success(std::nullopt);
    QSqlQuery q(db);
    q.prepare(QStringLiteral("SELECT rule_id,conditions_json,node_id,rule_version,point_id,binding_id,channel_id "
        "FROM project_alarm_rules WHERE revision_id=? AND node_id=? AND enabled=1 ORDER BY rule_id LIMIT 257 FOR UPDATE"));
    q.addBindValue(revisionId.toString()); q.addBindValue(node.toString());
    if (!q.exec()) return R::failure(sqlError(q.lastError()));
    QVector<alarm::AlarmRule> rules;
    while (q.next()) {
        if (deadline.hasExpired()) return R::failure(error(DbErrorCode::Timeout));
        if (rules.size() >= alarm::AlarmEventRecovery::MaximumRules) return R::failure(error(DbErrorCode::CapacityExceeded));
        QJsonParseError parse;
        const auto document = QJsonDocument::fromJson(q.value(1).toByteArray(), &parse);
        auto object = document.object();
        if (parse.error != QJsonParseError::NoError || !document.isObject()) return R::failure(error(DbErrorCode::InvalidData));
        for (const auto *field : {"projectId","configRevision","ruleId","nodeId","ruleVersion","pointId","bindingId","channelId"})
            if (object.contains(field)) return R::failure(error(DbErrorCode::InvalidData));
        object["projectId"] = project.toString(); object["configRevision"] = revisionId.toString();
        object["ruleId"] = q.value(0).toString(); object["nodeId"] = q.value(2).toString();
        object["ruleVersion"] = q.value(3).toString(); object["pointId"] = q.value(4).toString();
        object["bindingId"] = q.value(5).toString(); object["channelId"] = q.value(6).toString();
        alarm::AlarmRule rule;
        if (!alarm::decodeAlarmRule(QJsonDocument(object).toJson(QJsonDocument::Compact), &rule)) return R::failure(error(DbErrorCode::InvalidData));
        if(rule.kind==alarm::AlarmConditionKind::CrossPoint||alarm::connectionAlarm(rule))continue;
        rules.push_back(std::move(rule));
    }
    return R::success(std::move(rules));
}
}
class MySqlAlarmRecoveryRepository::Impl : public Connection {};
MySqlAlarmRecoveryRepository::MySqlAlarmRecoveryRepository(std::unique_ptr<Impl> p) : m_impl(std::move(p)) {}
MySqlAlarmRecoveryRepository::~MySqlAlarmRecoveryRepository() = default;
DbResult<std::unique_ptr<MySqlAlarmRecoveryRepository>> MySqlAlarmRecoveryRepository::connect(
    const MySqlProbeConfig &config, QStringView password) {
    using R = DbResult<std::unique_ptr<MySqlAlarmRecoveryRepository>>;
    auto p = std::make_unique<Impl>();
    if (!p->open(config,password)) return R::failure(error());
    return R::success(std::unique_ptr<MySqlAlarmRecoveryRepository>(new MySqlAlarmRecoveryRepository(std::move(p))));
}
DbResult<QVector<alarm::AlarmRecoveryStoredRecord>> MySqlAlarmRecoveryRepository::query(
    QStringView projectId, QStringView pointId, qsizetype limit, quint64 afterOrdinal) {
    using R = DbResult<QVector<alarm::AlarmRecoveryStoredRecord>>;
    const auto access = m_impl->owner.verifyAccess(QStringLiteral("alarm-recovery"));
    if (!access) return R::failure(access.error());
    if (!id(projectId) || !id(pointId) || limit < 1 || limit > 100
        || afterOrdinal == std::numeric_limits<quint64>::max()) return R::failure(error(DbErrorCode::InvalidData));
    auto &db=m_impl->db;if(!db.transaction())return R::failure(error());const auto fail=[&](DbError e){db.rollback();return R::failure(e);};auto guard=history_retention::lockGuard(db);if(!guard)return fail(guard.error());
    QSqlQuery q(db);
    q.prepare(selection + QStringLiteral("WHERE project_id=? AND point_id=? AND ordinal>? ORDER BY ordinal LIMIT ?"));
    q.addBindValue(projectId.toString()); q.addBindValue(pointId.toString());
    q.addBindValue(QString::number(afterOrdinal)); q.addBindValue(int(limit));
    if (!q.exec()) return fail(sqlError(q.lastError()));
    QVector<alarm::AlarmRecoveryStoredRecord> rows;
    while (q.next()) {
        auto row = readRecord(q); if (!row) return fail(row.error());
        const auto &r=row.value().record;auto source=retention_task::matchesRetainedEventSource(db,{"eventInputs",r.stream.projectId,{},r.stream.nodeId,r.stream.streamId},r.sequence,r.event);if(!source)return fail(source.error());
        rows.push_back(row.takeValue());
    }
    db.rollback();return R::success(std::move(rows));
}
DbResult<event::EventConsumerCheckpoint> MySqlAlarmRecoveryRepository::commit(const alarm::AlarmRecoveryCandidate &candidate) {
    using R = DbResult<event::EventConsumerCheckpoint>;
    const auto access = m_impl->owner.verifyAccess(QStringLiteral("alarm-recovery"));
    if (!access) return R::failure(access.error());
    const auto &expected = candidate.expected;
    if (!stream(expected.stream) || expected.consumerId != alarm::AlarmEventRecovery::consumerId()
        || !expected.nextSequence || candidate.nextSequence <= expected.nextSequence
        || candidate.nextSequence - expected.nextSequence > alarm::AlarmEventRecovery::MaximumInputs
        || candidate.processed != qsizetype(candidate.nextSequence - expected.nextSequence)
        || expected.rowVersion == std::numeric_limits<quint64>::max()
        || (!expected.rowVersion && (expected.nextSequence != 1 || !expected.stateBytes.isEmpty()))
        || !alarm::AlarmEventRecovery::validateState(expected.stream,expected.nextSequence,expected.stateBytes)
        || !alarm::AlarmEventRecovery::validateState(expected.stream,candidate.nextSequence,candidate.stateBytes)
        || candidate.records.size() > alarm::AlarmEventRecovery::MaximumRecords)
        return R::failure(error(DbErrorCode::InvalidData));
    QVector<QByteArray> bytes; QSet<QString> recordIds; qsizetype total = 0;
    for (const auto &record : candidate.records) {
        const auto encoded = alarm::encodeAlarmRecoveryRecord(record);
        if (encoded.isEmpty() || !sameStream(record.stream,expected.stream)
            || record.sequence < expected.nextSequence || record.sequence >= candidate.nextSequence
            || recordIds.contains(record.recordId)) return R::failure(error(DbErrorCode::InvalidData));
        recordIds.insert(record.recordId); total += encoded.size();
        if (total > alarm::AlarmEventRecovery::MaximumOutputBytes) return R::failure(error(DbErrorCode::InvalidData));
        bytes.push_back(encoded);
    }
    QDeadlineTimer deadline(10000);
    auto &db = m_impl->db;
    if (!db.transaction()) return R::failure(error());
    auto fail = [&](DbError e) { db.rollback(); return R::failure(std::move(e)); };
    auto guard=history_retention::lockGuard(db);if(!guard)return fail(guard.error());const auto &s=expected.stream;auto retained=retention_task::rawHead(db,{"eventInputs",s.projectId,{},s.nodeId,s.streamId});if(!retained)return fail(retained.error());if(expected.nextSequence<retained.value().payload["retainedFrom"].toString().toULongLong())return fail(retention_task::error(DbErrorCode::Conflict,"EVENT_RETAINED_INPUT_GAP"));
    // Match ingress lock order. Historical processing must never get ahead of
    // the durable, contiguous raw-input high water.
    QSqlQuery input(db);
    input.prepare(QStringLiteral("SELECT next_sequence FROM event_input_streams WHERE project_id=? AND node_id=? AND stream_id=? FOR UPDATE"));
    bindStream(input,expected.stream);
    if (!input.exec()) return fail(sqlError(input.lastError()));
    if (!input.next() || candidate.nextSequence > input.value(0).toULongLong()) return fail(error(DbErrorCode::Conflict));
    input.finish();
    QSqlQuery old(db);
    old.prepare(QStringLiteral("SELECT next_sequence,row_version,state_bytes FROM event_consumer_checkpoints "
        "WHERE project_id=? AND node_id=? AND stream_id=? AND consumer_id=? FOR UPDATE"));
    bindStream(old,expected.stream); old.addBindValue(expected.consumerId);
    if (!old.exec()) return fail(sqlError(old.lastError()));
    const bool exists = old.next();
    const bool retry = exists && old.value(0).toULongLong() == candidate.nextSequence
        && old.value(1).toULongLong() == expected.rowVersion + 1 && old.value(2).toByteArray() == candidate.stateBytes;
    if (!retry && (exists != (expected.rowVersion != 0) || (exists &&
        (old.value(0).toULongLong() != expected.nextSequence || old.value(1).toULongLong() != expected.rowVersion
        || old.value(2).toByteArray() != expected.stateBytes)))) return fail(error(DbErrorCode::Conflict));
    old.finish();
    QSqlQuery raw(db);
    raw.prepare(QStringLiteral("SELECT sequence,event_id,event_bytes FROM event_inputs "
        "WHERE project_id=? AND node_id=? AND stream_id=? AND sequence>=? AND sequence<? ORDER BY sequence"));
    bindStream(raw,expected.stream); raw.addBindValue(QString::number(expected.nextSequence));
    raw.addBindValue(QString::number(candidate.nextSequence));
    if (!raw.exec()) return fail(sqlError(raw.lastError()));
    QMap<quint64,QJsonObject> inputs; quint64 next = expected.nextSequence; qsizetype rawBytes = 0;
    while (raw.next()) {
        if (deadline.hasExpired()) return fail(error(DbErrorCode::Timeout));
        const auto encoded = raw.value(2).toByteArray(); rawBytes += encoded.size();
        QJsonParseError parse; const auto document = QJsonDocument::fromJson(encoded,&parse);
        integration::forward_::ForwardEvent event;
        if (rawBytes > alarm::AlarmEventRecovery::MaximumInputBytes || parse.error != QJsonParseError::NoError
            || !document.isObject() || !integration::forward_::EventBatchCodec::decodeEvent(document.object(),&event)
            || event.sequence != next || raw.value(0).toULongLong() != next || event.eventId != raw.value(1).toString())
            return fail(error(DbErrorCode::InvalidData));
        inputs.insert(next,document.object()); ++next;
    }
    raw.finish();
    if (next != candidate.nextSequence) return fail(error(DbErrorCode::InvalidData));
    // Re-run the pure reducer from locked input and original published rules.
    // A separately valid but altered state, fabricated missing-rule gap or
    // omitted output can never advance the consumer position.
    event::EventConsumerPage page; page.checkpoint = expected;
    for (const auto &rawEvent : inputs) page.events.append(rawEvent);
    const auto reduced = alarm::AlarmEventRecovery::prepare(page,
        [&](QStringView project, QStringView revision, QStringView node) {
            return loadRules(db,project,revision,node,deadline);
        }, candidate.records.isEmpty() ? realtime::UtcInstant{} : candidate.records.first().processedTime);
    if (!reduced) return fail(reduced.error());
    if (reduced.value().stateBytes != candidate.stateBytes || reduced.value().nextSequence != candidate.nextSequence
        || reduced.value().records.size() != candidate.records.size()) return fail(error(DbErrorCode::Conflict));
    for (qsizetype i = 0; i < candidate.records.size(); ++i)
        if (!sameEvidence(reduced.value().records[i],candidate.records[i])) return fail(error(DbErrorCode::Conflict));
    for (qsizetype i = 0; i < candidate.records.size(); ++i) {
        if (deadline.hasExpired()) return fail(error(DbErrorCode::Timeout));
        const auto &record = candidate.records[i];
        if (inputs.value(record.sequence) != record.event) return fail(error(DbErrorCode::InvalidData));
        QSqlQuery existing(db); existing.prepare(selection + QStringLiteral("WHERE record_id=? FOR UPDATE"));
        existing.addBindValue(record.recordId);
        if (!existing.exec()) return fail(sqlError(existing.lastError()));
        if (existing.next()) {
            auto persisted = readRecord(existing);
            if (!persisted) return fail(persisted.error());
            if (!sameEvidence(persisted.value().record,record)) return fail(error(DbErrorCode::Conflict));
            continue;
        }
        existing.finish();
        if (retry) return fail(error(DbErrorCode::InvalidData));
        QSqlQuery insert(db);
        insert.prepare(QStringLiteral("INSERT INTO alarm_recovery_records "
            "(record_id,project_id,node_id,stream_id,sequence,config_revision,point_id,record_kind,rule_id,rule_fingerprint,record_json) "
            "VALUES (?,?,?,?,?,?,?,?,?,?,?)"));
        insert.addBindValue(record.recordId); bindStream(insert,record.stream);
        insert.addBindValue(QString::number(record.sequence)); insert.addBindValue(record.configRevision);
        insert.addBindValue(record.pointId); insert.addBindValue(kind(record));
        insert.addBindValue(record.rule ? QVariant(record.ruleId) : QVariant(QMetaType::fromType<QString>()));
        insert.addBindValue(record.rule ? QVariant(fingerprint(record)) : QVariant(QMetaType::fromType<QString>()));
        insert.addBindValue(bytes[i]);
        if (!insert.exec()) return fail(sqlError(insert.lastError()));
    }
    if (deadline.hasExpired()) return fail(error(DbErrorCode::Timeout));
    if (!retry) {
        QSqlQuery write(db);
        if (exists) {
            write.prepare(QStringLiteral("UPDATE event_consumer_checkpoints SET next_sequence=?,row_version=?,state_bytes=? "
                "WHERE project_id=? AND node_id=? AND stream_id=? AND consumer_id=? AND row_version=?"));
            write.addBindValue(QString::number(candidate.nextSequence)); write.addBindValue(QString::number(expected.rowVersion+1));
            write.addBindValue(candidate.stateBytes.isNull() ? QByteArray("") : candidate.stateBytes);
            bindStream(write,expected.stream); write.addBindValue(expected.consumerId); write.addBindValue(QString::number(expected.rowVersion));
        } else {
            write.prepare(QStringLiteral("INSERT INTO event_consumer_checkpoints "
                "(project_id,node_id,stream_id,consumer_id,next_sequence,row_version,state_bytes) VALUES (?,?,?,?,?,1,?)"));
            bindStream(write,expected.stream); write.addBindValue(expected.consumerId);
            write.addBindValue(QString::number(candidate.nextSequence)); write.addBindValue(candidate.stateBytes.isNull() ? QByteArray("") : candidate.stateBytes);
        }
        if (!write.exec()) return fail(sqlError(write.lastError()));
        if (write.numRowsAffected() != 1) return fail(error(DbErrorCode::Conflict));
    }
    if (!db.commit()) { db.rollback(); return R::failure(error(DbErrorCode::CommitResultUnknown)); }
    auto checkpoint = expected; checkpoint.nextSequence = candidate.nextSequence;
    checkpoint.rowVersion++; checkpoint.stateBytes = candidate.stateBytes;
    return R::success(std::move(checkpoint));
}
} // namespace powercommscada::persistence::mysql
