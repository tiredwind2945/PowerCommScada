#include "powercommscada/alarm/AlarmRuntimeProcessor.h"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include "powercommscada/realtime/PointPartitionCheckpointCodec.h"

#include <limits>

namespace powercommscada::alarm {
namespace {
persistence::DbError failure(persistence::DbErrorCode code, QString message, QString diagnostic)
{
    return {code, std::move(message), std::move(diagnostic), false};
}
QString key(const AlarmRule &rule)
{
    return rule.projectId + QChar(0x1f) + rule.configRevision + QChar(0x1f) + rule.ruleId;
}
QString inputId(const realtime::PointPartitionIdentity &identity, quint64 sequence, QStringView pointId)
{
    const QJsonObject object{{"projectId", identity.projectId}, {"nodeId", identity.nodeId},
        {"instanceId", identity.instanceId}, {"configRevision", identity.configRevision}, {"streamId", identity.streamId},
        {"sequence", QString::number(sequence)}, {"pointId", pointId.toString()}};
    return QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(object).toJson(QJsonDocument::Compact),
        QCryptographicHash::Sha256).toHex());
}
bool validRules(const QVector<AlarmRule> &rules, const realtime::PointPartitionIdentity &identity)
{
    if (rules.size() > MaximumAlarmRuntimeRules) return false;
    QSet<QString> ids;
    for (const auto &rule : rules) {
        if (!validateAlarmRule(rule) || rule.projectId != identity.projectId || rule.nodeId != identity.nodeId
            || rule.configRevision != identity.configRevision || ids.contains(rule.ruleId)) return false;
        ids.insert(rule.ruleId);
    }
    return true;
}
AlarmRuntimeRecord record(const AlarmStateMachine &machine)
{
    return {machine.rule(), machine.state(), machine.checkpoint()};
}
}
persistence::DbResult<AlarmStateMachine *> AlarmRuntimeProcessor::machine(const AlarmRule &rule)
{
    using Result = persistence::DbResult<AlarmStateMachine *>;
    if (!validateAlarmRule(rule)) return Result::failure(failure(persistence::DbErrorCode::InvalidData,
        QStringLiteral("告警运行规则无效"), QStringLiteral("ALARM_RULE_INVALID")));
    const auto identifier = key(rule); auto found = m_state.machines.find(identifier);
    if (found != m_state.machines.end()) {
        if (alarmRuleFingerprint(found->second->rule()) != alarmRuleFingerprint(rule))
            return Result::failure(failure(persistence::DbErrorCode::Conflict,
                QStringLiteral("已发布告警规则与运行规则不一致"), QStringLiteral("ALARM_RULE_CHANGED")));
        return Result::success(found->second.get());
    }
    if (m_state.machines.size() >= size_t(MaximumAlarmRuntimeRules))
        return Result::failure(failure(persistence::DbErrorCode::CapacityExceeded,
            QStringLiteral("告警运行规则超过 256 条上限"), QStringLiteral("ALARM_RUNTIME_RULE_LIMIT")));
    auto loaded = m_repository.findState(rule);
    if (!loaded) return Result::failure(loaded.error());
    auto fresh = std::make_unique<AlarmStateMachine>(rule);
    if (loaded.value() && (!validateAlarmRuntimeRecord(*loaded.value())
        || !fresh->restoreStale(loaded.value()->checkpointBytes)))
        return Result::failure(failure(persistence::DbErrorCode::InvalidData,
            QStringLiteral("告警检查点恢复失败"), QStringLiteral("ALARM_RESTORE_INVALID")));
    auto *pointer = fresh.get(); m_state.machines.emplace(identifier, std::move(fresh));
    return Result::success(pointer);
}
persistence::DbResult<void> AlarmRuntimeProcessor::persist(
    AlarmStateMachine &machine, const PreparedAlarmChange &prepared, const Authorize &authorize)
{
    using Result = persistence::DbResult<void>;
    if (prepared.decision != AlarmDecision::Prepared && prepared.decision != AlarmDecision::ResyncRequired)
        return Result::failure(failure(persistence::DbErrorCode::Conflict,
            QStringLiteral("告警输入不在可信同步边界内"), QStringLiteral("ALARM_INPUT_REJECTED")));
    const AlarmRuntimeRecord candidate{machine.rule(), prepared.state, machine.checkpoint(prepared)};
    if (!validateAlarmRuntimeRecord(candidate))
        return Result::failure(failure(persistence::DbErrorCode::InvalidData,
            QStringLiteral("告警候选检查点无效"), QStringLiteral("ALARM_CANDIDATE_INVALID")));
    if (authorize && !authorize()) return Result::failure(failure(persistence::DbErrorCode::PermissionDenied,
        QStringLiteral("告警确认权限已失效"), QStringLiteral("ALARM_ACK_DENIED")));
    const auto saved = m_repository.replaceState(candidate, prepared.expectedRowVersion, prepared.transition);
    if (!saved) return saved;
    if (!machine.commit(prepared)) return Result::failure(failure(persistence::DbErrorCode::Internal,
        QStringLiteral("已提交告警状态不能安装"), QStringLiteral("ALARM_COMMIT_INSTALL_FAILED")));
    return Result::success();
}
persistence::DbResult<qsizetype> AlarmRuntimeProcessor::processBoundary(
    const realtime::PointPartitionSnapshot &snapshot, const QVector<AlarmRule> &rules)
{
    using Result = persistence::DbResult<qsizetype>;
    realtime::PointPartitionStore validator;
    if (!snapshot.nextSequence || snapshot.sequenceExhausted || !validator.installSnapshot(snapshot)
        || !validRules(rules, snapshot.identity))
        return Result::failure(failure(persistence::DbErrorCode::InvalidData,
            QStringLiteral("告警同步边界或规则无效"), QStringLiteral("ALARM_BOUNDARY_INVALID")));
    // A publication retires every node's old revision for this project.
    for (auto it = m_state.machines.begin(); it != m_state.machines.end();) {
        const auto &old = it->second->rule();
        if (old.projectId == snapshot.identity.projectId
            && old.configRevision != snapshot.identity.configRevision) {
            if (it->second->state().lastPoint) {
                const auto saved = persist(*it->second, it->second->prepareStale());
                if (!saved && saved.error().code != persistence::DbErrorCode::Conflict) return Result::failure(saved.error());
            }
            it = m_state.machines.erase(it);
        } else ++it;
    }
    qsizetype changed = 0;
    for (const auto &rule : rules) {
        const auto point = snapshot.points.constFind(rule.pointId);
        if (point == snapshot.points.cend()) return Result::failure(failure(persistence::DbErrorCode::InvalidData,
            QStringLiteral("告警规则点位不在完整快照内"), QStringLiteral("ALARM_BOUNDARY_POINT_MISSING")));
        auto selected = machine(rule); if (!selected) return Result::failure(selected.error());
        const quint64 sequence = snapshot.nextSequence - 1;
        const AlarmInput input{snapshot.identity, sequence, inputId(snapshot.identity, sequence, rule.pointId),
            AlarmInputOrigin::Live, point.value()};
        const auto prepared = selected.value()->prepareBoundary(input);
        const auto saved = persist(*selected.value(), prepared);
        if (!saved) return Result::failure(saved.error());
        ++changed;
    }
    return Result::success(changed);
}
persistence::DbResult<QVector<AlarmRuntimeRecord>> AlarmRuntimeProcessor::captureBoundary(
    const realtime::PointPartitionSnapshot &snapshot, const QVector<AlarmRule> &rules) const
{
    using Result = persistence::DbResult<QVector<AlarmRuntimeRecord>>;
    realtime::PointPartitionStore validator;
    if (!snapshot.nextSequence || snapshot.sequenceExhausted
        || snapshot.availability != realtime::PartitionAvailability::Current
        || !validator.installSnapshot(snapshot) || !validRules(rules,snapshot.identity))
        return Result::failure(failure(persistence::DbErrorCode::InvalidData,
            QStringLiteral("告警归档边界或原规则无效"),QStringLiteral("ALARM_CAPTURE_INVALID")));
    QVector<AlarmRuntimeRecord> records;
    for (const auto &rule : rules) {
        const auto found = m_state.machines.find(key(rule));
        const auto point = snapshot.points.constFind(rule.pointId);
        if (found == m_state.machines.cend() || point == snapshot.points.cend()
            || alarmRuleFingerprint(found->second->rule()) != alarmRuleFingerprint(rule))
            return Result::failure(failure(persistence::DbErrorCode::Conflict,
                QStringLiteral("告警归档需要已经提交的完整原边界"),QStringLiteral("ALARM_CAPTURE_MISSING")));
        const auto &state = found->second->state();
        if (!state.synchronized || !state.lastPoint || state.lastSequence != snapshot.nextSequence-1
            || state.identity.projectId != snapshot.identity.projectId || state.identity.nodeId != snapshot.identity.nodeId
            || state.identity.instanceId != snapshot.identity.instanceId || state.identity.configRevision != snapshot.identity.configRevision
            || state.identity.streamId != snapshot.identity.streamId)
            return Result::failure(failure(persistence::DbErrorCode::Conflict,
                QStringLiteral("告警状态未停在请求的可信边界"),QStringLiteral("ALARM_CAPTURE_CONTEXT_CHANGED")));
        auto expected = snapshot; expected.points.clear(); expected.sourceGenerations.clear();
        expected.points.insert(point->pointId,*point); expected.sourceGenerations.insert(point->bindingId,point->sourceGeneration);
        auto actual = expected; actual.points.clear(); actual.sourceGenerations.clear();
        actual.points.insert(state.lastPoint->pointId,*state.lastPoint);
        actual.sourceGenerations.insert(state.lastPoint->bindingId,state.lastPoint->sourceGeneration);
        QByteArray expectedBytes,actualBytes;
        if (!realtime::PointPartitionCheckpointCodec::encode(expected,&expectedBytes)
            || !realtime::PointPartitionCheckpointCodec::encode(actual,&actualBytes) || expectedBytes != actualBytes)
            return Result::failure(failure(persistence::DbErrorCode::Conflict,
                QStringLiteral("告警状态与原快照点证据不同"),QStringLiteral("ALARM_CAPTURE_POINT_CHANGED")));
        auto frozen = record(*found->second);
        if (!validateAlarmRuntimeRecord(frozen))
            return Result::failure(failure(persistence::DbErrorCode::InvalidData,
                QStringLiteral("告警归档检查点无效"),QStringLiteral("ALARM_CAPTURE_CHECKPOINT_INVALID")));
        records.append(std::move(frozen));
    }
    return Result::success(std::move(records));
}
persistence::DbResult<qsizetype> AlarmRuntimeProcessor::processBatch(
    const realtime::PointPartitionBatch &batch, const QVector<AlarmRule> &rules, realtime::UtcInstant processedTime)
{
    using Result = persistence::DbResult<qsizetype>;
    if (!batch.sessionEpoch || batch.updates.isEmpty() || batch.updates.size() > 1024
        || processedTime.nanos >= 1000000000 || !validRules(rules, batch.identity))
        return Result::failure(failure(persistence::DbErrorCode::InvalidData,
            QStringLiteral("告警实时批次或规则无效"), QStringLiteral("ALARM_BATCH_INVALID")));
    qsizetype changed = 0;
    for (const auto &update : batch.updates) {
        for (const auto &rule : rules) {
            if (rule.pointId != update.point.pointId) continue;
            auto selected = machine(rule); if (!selected) return Result::failure(selected.error());
            const AlarmInput input{batch.identity, update.sequence, inputId(batch.identity, update.sequence, rule.pointId),
                AlarmInputOrigin::Live, update.point};
            const auto prepared = selected.value()->prepareLive(input, processedTime);
            if (prepared.decision == AlarmDecision::DuplicateOrOld) continue;
            const auto saved = persist(*selected.value(), prepared);
            if (!saved) return Result::failure(saved.error());
            if (prepared.decision == AlarmDecision::ResyncRequired) return Result::failure(failure(persistence::DbErrorCode::Conflict,
                QStringLiteral("告警输入来源变化，需要重新同步"), QStringLiteral("ALARM_RESYNC_REQUIRED")));
            const auto &shelving=selected.value()->state().shelving;
            const bool maintenance=shelving && shelving->ruleScope && alarmShelvingActive(*shelving,selected.value()->state().occurrenceId,processedTime);
            if (!maintenance && prepared.transition && rule.kind != AlarmConditionKind::HeartbeatTimeout && m_observer) m_observer(*prepared.transition,batch.sessionEpoch);
            ++changed;
        }
    }
    return Result::success(changed);
}
persistence::DbResult<bool> AlarmRuntimeProcessor::processElapsed(const AlarmRule &rule,
    quint64 expectedRowVersion, quint64 elapsedMillis,
    realtime::UtcInstant processedTime, const Authorize &stillCurrent)
{
    using Result = persistence::DbResult<bool>;
    const auto found = m_state.machines.find(key(rule));
    if (!validateAlarmRule(rule) || found == m_state.machines.end()
        || alarmRuleFingerprint(found->second->rule()) != alarmRuleFingerprint(rule)
        || !stillCurrent || !stillCurrent())
        return Result::failure(failure(persistence::DbErrorCode::Conflict,
            QStringLiteral("告警延时缺少当前运行证据"), QStringLiteral("ALARM_DELAY_NOT_CURRENT")));
    auto &machine = *found->second;
    const auto prepared = machine.prepareElapsed(expectedRowVersion, elapsedMillis, processedTime);
    if (prepared.decision == AlarmDecision::DuplicateOrOld) return Result::success(false);
    const auto saved = persist(machine, prepared, stillCurrent);
    if (!saved) return Result::failure(saved.error());
    // Timer-driven transitions deliberately do not enter the live-input action
    // observer. Its current contract requires an actual incoming input event.
    return Result::success(true);
}
persistence::DbResult<void> AlarmRuntimeProcessor::markStale(QStringView projectId, QStringView nodeId)
{
    for (auto &[identifier, selected] : m_state.machines) {
        Q_UNUSED(identifier);
        if (selected->rule().projectId != projectId || selected->rule().nodeId != nodeId
            || !selected->state().lastPoint || (!selected->state().synchronized && selected->state().indeterminate)) continue;
        const auto saved = persist(*selected, selected->prepareStale());
        if (!saved && saved.error().code != persistence::DbErrorCode::Conflict) return saved;
    }
    return persistence::DbResult<void>::success();
}
persistence::DbResult<AlarmRuntimeRecord> AlarmRuntimeProcessor::acknowledge(
    const AlarmRule &rule, const AlarmAcknowledgement &ack, quint64 expectedRowVersion, const Authorize &authorize)
{
    using Result = persistence::DbResult<AlarmRuntimeRecord>;
    if (!authorize || !authorize()) return Result::failure(failure(persistence::DbErrorCode::PermissionDenied,
        QStringLiteral("告警确认权限已失效"), QStringLiteral("ALARM_ACK_DENIED")));
    auto selected = machine(rule); if (!selected) return Result::failure(selected.error());
    const auto prepared = ack.shelving ? selected.value()->prepareShelving(*ack.shelving) : selected.value()->prepareAcknowledgement(ack);
    if (prepared.decision == AlarmDecision::DuplicateOrOld) return Result::success(record(*selected.value()));
    if (selected.value()->state().rowVersion != expectedRowVersion)
        return Result::failure(failure(persistence::DbErrorCode::Conflict,
            QStringLiteral("告警状态已经变化，请重新读取"), QStringLiteral("ALARM_STATE_VERSION_CONFLICT")));
    const auto saved = persist(*selected.value(), prepared, authorize);
    if (!saved) return Result::failure(saved.error());
    return Result::success(record(*selected.value()));
}
} // namespace powercommscada::alarm
