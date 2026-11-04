#include "powercommscada/alarm/AlarmRuntimeProcessor.h"
#include "powercommscada/alarm/ObservationMonoCheckpoint.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "powercommscada/alarm/ObservationRecovery.h"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include "powercommscada/realtime/PointPartitionCheckpointCodec.h"

#include <limits>
#include <algorithm>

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
    QList<AlarmRuleRecord> records;for(const auto &rule:rules)records.append({rule});
    return validateAlarmRuleDependencies(records);
}
AlarmRuntimeRecord record(const AlarmStateMachine &machine)
{
    return {machine.rule(), machine.state(), machine.checkpoint()};
}
// This adapter only stages domain values. The owner commits a bounded group
// before installing any of these values in the externally visible machines.
class StagingRepository final : public IAlarmRuntimeRepository
{
public:
    using Write = std::function<persistence::DbResult<void>(const AlarmRuntimeWrite &)>;
    StagingRepository(IAlarmRuntimeRepository &source, Write write)
        : m_source(source), m_write(std::move(write)) {}
    persistence::DbResult<std::optional<AlarmRuntimeRecord>> findState(const AlarmRule &rule) override
    { return m_source.findState(rule); }
    persistence::DbResult<QVector<AlarmRuntimeRecord>> listStates(QStringView project, QStringView revision,
        qsizetype limit, QStringView after) override
    { return m_source.listStates(project, revision, limit, after); }
    persistence::DbResult<QVector<AlarmTransitionRecord>> listTransitions(QStringView project, QStringView revision,
        QStringView rule, qsizetype limit, quint64 after) override
    { return m_source.listTransitions(project, revision, rule, limit, after); }
    persistence::DbResult<void> replaceState(const AlarmRuntimeRecord &candidate, quint64 expected,
        const std::optional<AlarmTransition> &transition) override
    { return m_write({candidate, expected, transition}); }
private:
    IAlarmRuntimeRepository &m_source;
    Write m_write;
};
}
persistence::DbResult<void> AlarmRuntimeProcessor::adoptObservationMono(const ObservationMonoCheckpoint &c,const Authorize &current,const QVector<AlarmTransitionRecord> &events,quint64 epoch){
 using Out=persistence::DbResult<void>;const auto conflict=[](){return Out::failure(failure(persistence::DbErrorCode::Conflict,QStringLiteral("原始计时状态尚未完成精确SQL读回"),QStringLiteral("MONO_ADOPTION_UNCONFIRMED")));};
 if(!validateObservationMonoCheckpoint(c)||!current||!current()||events.size()>4096)return conflict();std::map<QString,std::unique_ptr<AlarmStateMachine>> replacements;qsizetype extra=0;
 for(const auto &r:c.states){const auto id=key(r.rule);if(!m_state.machines.count(id))++extra;auto persisted=m_repository.findState(r.rule);if(!persisted||!persisted.value()||encodeAlarmRuntimeRecord(*persisted.value())!=encodeAlarmRuntimeRecord(r))return conflict();auto machine=std::make_unique<AlarmStateMachine>(r.rule);machine->m_state=r.state;replacements.emplace(id,std::move(machine));}
 if(qsizetype(m_state.machines.size())+extra>MaximumAlarmRuntimeRules)return Out::failure(failure(persistence::DbErrorCode::CapacityExceeded,{},QStringLiteral("ALARM_RUNTIME_CAPACITY_EXCEEDED")));
 for(const auto &t:events)if(!validateAlarmTransition(t.rule,t.transition)||t.transition.identity.streamId!=c.streamId||t.transition.sequence>=c.nextSequence)return conflict();if(!current())return conflict();for(auto &[id,machine]:replacements)m_state.machines.insert_or_assign(id,std::move(machine));if(m_observer&&epoch)for(const auto &t:events){if(!current())break;m_observer(t.transition,epoch);}return Out::success();
}
persistence::DbResult<void> AlarmRuntimeProcessor::adoptCommittedInstallationCurrent(const ObservationRecoveryInstallation &receipt,const Authorize &authorized){
 using Out=persistence::DbResult<void>;const auto invalid=[](){return Out::failure(failure(persistence::DbErrorCode::Conflict,QStringLiteral("原安装已经提交，当前持久状态尚未完成装载"),QStringLiteral("OBSERVATION_INSTALL_CURRENT_ADOPTION_UNCONFIRMED")));};
 if(!authorized||!authorized()||encodeObservationRecoveryInstallation(receipt).isEmpty())return invalid();std::map<QString,std::unique_ptr<AlarmStateMachine>> staged;
 for(const auto &old:receipt.states){const auto current=m_repository.findState(old.rule);if(!current||!current.value()||!validateAlarmRuntimeRecord(*current.value())||alarmRuleFingerprint(current.value()->rule)!=alarmRuleFingerprint(old.rule)||current.value()->state.rowVersion<old.state.rowVersion)return invalid();auto machine=std::make_unique<AlarmStateMachine>(current.value()->rule);machine->m_state=current.value()->state;staged.emplace(key(old.rule),std::move(machine));}
 size_t additions=0;for(const auto &[id,machine]:staged)if(!m_state.machines.count(id))++additions;if(additions>size_t(MaximumAlarmRuntimeRules)||m_state.machines.size()>size_t(MaximumAlarmRuntimeRules)-additions)return Out::failure(failure(persistence::DbErrorCode::CapacityExceeded,{},QStringLiteral("OBSERVATION_INSTALL_RUNTIME_CAPACITY")));
 if(!authorized())return invalid();for(auto &[id,machine]:staged)m_state.machines.insert_or_assign(id,std::move(machine));return Out::success();
}
persistence::DbResult<void> AlarmRuntimeProcessor::adoptRecoveryInstallation(const ObservationRecoveryInstallation &receipt,const Authorize &authorized){
    using Out=persistence::DbResult<void>;
    const auto invalid=[](){return Out::failure(failure(persistence::DbErrorCode::Conflict,QStringLiteral("恢复安装收据与当前持久状态不一致"),QStringLiteral("OBSERVATION_INSTALL_ADOPTION_CONFLICT")));};
    if(!authorized||!authorized()||encodeObservationRecoveryInstallation(receipt).isEmpty())return invalid();
    std::map<QString,std::unique_ptr<AlarmStateMachine>> staged;
    for(const auto &r:receipt.states){const auto current=m_repository.findState(r.rule);if(!current||!current.value()||encodeAlarmRuntimeRecord(*current.value())!=encodeAlarmRuntimeRecord(r))return invalid();
        auto machine=std::make_unique<AlarmStateMachine>(r.rule);if(!machine->restoreStale(r.checkpointBytes))return invalid();staged.emplace(key(r.rule),std::move(machine));}
    size_t additions=0;for(const auto &entry:staged)if(!m_state.machines.count(entry.first))++additions;
    if(additions>size_t(MaximumAlarmRuntimeRules)||m_state.machines.size()>size_t(MaximumAlarmRuntimeRules)-additions)
        return Out::failure(failure(persistence::DbErrorCode::CapacityExceeded,QStringLiteral("恢复检查点超过告警运行容量"),QStringLiteral("OBSERVATION_INSTALL_RUNTIME_CAPACITY")));
    if(!authorized())return invalid();
    for(auto &entry:staged)m_state.machines.insert_or_assign(entry.first,std::move(entry.second));
    return Out::success();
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
    AlarmStateMachine &machine, const PreparedAlarmChange &prepared, const Authorize &authorize,bool evidenceGuard)
{
    using Result = persistence::DbResult<void>;
    if (prepared.decision != AlarmDecision::Prepared && prepared.decision != AlarmDecision::ResyncRequired)
        return Result::failure(failure(persistence::DbErrorCode::Conflict,
            QStringLiteral("告警输入不在可信同步边界内"), QStringLiteral("ALARM_INPUT_REJECTED")));
    const AlarmRuntimeRecord candidate{machine.rule(), prepared.state, machine.checkpoint(prepared)};
    if (!validateAlarmRuntimeRecord(candidate))
        return Result::failure(failure(persistence::DbErrorCode::InvalidData,
            QStringLiteral("告警候选检查点无效"), QStringLiteral("ALARM_CANDIDATE_INVALID")));
    if (authorize && !authorize()) return Result::failure(evidenceGuard
        ? failure(persistence::DbErrorCode::Conflict,QStringLiteral("告警输入证据已失效"),QStringLiteral("ALARM_EVIDENCE_EXPIRED"))
        : failure(persistence::DbErrorCode::PermissionDenied,QStringLiteral("告警确认权限已失效"),QStringLiteral("ALARM_ACK_DENIED")));
    const auto saved = m_repository.replaceStateGuarded(candidate, prepared.expectedRowVersion, prepared.transition,authorize);
    if (!saved) return saved;
    if (!machine.commit(prepared)) return Result::failure(failure(persistence::DbErrorCode::Internal,
        QStringLiteral("已提交告警状态不能安装"), QStringLiteral("ALARM_COMMIT_INSTALL_FAILED")));
    return Result::success();
}
persistence::DbResult<void> AlarmRuntimeProcessor::staleConnection(const AlarmRule &rule) {
    auto selected=machine(rule);if(!selected)return persistence::DbResult<void>::failure(selected.error());
    if(!selected.value()->state().connection || (!selected.value()->state().synchronized && selected.value()->state().indeterminate))return persistence::DbResult<void>::success();
    return persist(*selected.value(),selected.value()->prepareStale());
}
persistence::DbResult<qsizetype> AlarmRuntimeProcessor::processConnection(const QVector<AlarmRule> &rules,const AlarmConnectionEvidence &e,realtime::UtcInstant time,const Authorize &current) {
    using R=persistence::DbResult<qsizetype>;qsizetype changed=0;
    if(!validateAlarmConnectionEvidence(e))return R::failure(failure(persistence::DbErrorCode::InvalidData,QStringLiteral("连接证据无效"),QStringLiteral("ALARM_CONNECTION_INVALID")));
    if(!rules.isEmpty())for(auto it=m_state.machines.begin();it!=m_state.machines.end();){
        if(it->second->rule().projectId==rules.first().projectId&&it->second->rule().configRevision!=rules.first().configRevision)it=m_state.machines.erase(it);else ++it;
    }
    for(const auto &rule:rules){
        if(!alarmConnectionMatches(rule,e))continue;
        auto selected=machine(rule);if(!selected)return R::failure(selected.error());
        const auto prepared=selected.value()->prepareConnection(e,time);
        if(prepared.decision==AlarmDecision::DuplicateOrOld)continue;
        const auto saved=persist(*selected.value(),prepared,current,true);if(!saved)return R::failure(saved.error());++changed;
    }
    return R::success(changed);
}
persistence::DbResult<qsizetype> AlarmRuntimeProcessor::processComposites(const QVector<AlarmRule> &rules,
    QStringView point,realtime::UtcInstant processed,bool boundary,bool timed,QStringView triggerRule)
{
    using R=persistence::DbResult<qsizetype>;qsizetype count=0;
    QHash<QString,QByteArray> trustedFingerprints,actualFingerprints;
    for(const auto &rule:rules){
        if(rule.kind!=AlarmConditionKind::CrossPoint||(!boundary&&std::none_of(rule.inputs.cbegin(),rule.inputs.cend(),[&](const auto &ref){return timed?ref.ruleId==triggerRule:ref.pointId==point;})))continue;
        if(trustedFingerprints.isEmpty())for(const auto &trusted:rules)trustedFingerprints.insert(trusted.ruleId,alarmRuleFingerprint(trusted));
        AlarmCompositeEvidence evidence;quint64 sequence=0;realtime::PointPartitionIdentity identity;
        for(const auto &ref:rule.inputs){
            auto sourceRule=rule;sourceRule.ruleId=ref.ruleId;const auto found=m_state.machines.find(key(sourceRule));
            if(found!=m_state.machines.end()&&!actualFingerprints.contains(ref.ruleId))actualFingerprints.insert(ref.ruleId,alarmRuleFingerprint(found->second->rule()));
            if(found==m_state.machines.end()||!trustedFingerprints.contains(ref.ruleId)||trustedFingerprints.value(ref.ruleId)!=actualFingerprints.value(ref.ruleId))
                return R::failure(failure(persistence::DbErrorCode::Conflict,QStringLiteral("跨点组合缺少当前来源规则"),QStringLiteral("ALARM_COMPOSITE_SOURCE_MISSING")));
            const auto &source=*found->second;if(evidence.operands.isEmpty())identity=source.state().identity;
            sequence=qMax(sequence,source.state().lastSequence);evidence.operands.append({source.rule(),source.checkpoint()});
            if(evidence.triggerRuleId.isEmpty()&&(boundary||(timed?ref.ruleId==triggerRule:ref.pointId==point)))evidence.triggerRuleId=ref.ruleId;
        }
        auto selected=machine(rule);if(!selected)return R::failure(selected.error());
        const auto prepared=selected.value()->prepareComposite(evidence,identity,sequence,processed,boundary,timed);
        if(prepared.decision==AlarmDecision::DuplicateOrOld)continue;
        const auto saved=persist(*selected.value(),prepared);if(!saved)return R::failure(saved.error());++count;
    }
    return R::success(count);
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
    const qsizetype capacity = qBound<qsizetype>(1, m_repository.maximumAtomicWrites(), MaximumAlarmAtomicWrites);
    if (capacity > 1) {
        // Keep old-revision retirement above on its existing path. Only the
        // current publication's baselines share a transaction, and every
        // composite still observes the preceding prepared source baselines.
        for (const auto &rule : rules) {
            if (connectionAlarm(rule)) continue;
            auto loaded = machine(rule);
            if (!loaded) return Result::failure(loaded.error());
        }
        State staged;
        for (const auto &[identifier, machine] : m_state.machines)
            staged.machines.emplace(identifier, std::make_unique<AlarmStateMachine>(*machine));
        QVector<AlarmRuntimeWrite> pending;
        QSet<QString> pendingRules;
        pending.reserve(capacity);
        const auto flush = [&]() -> persistence::DbResult<void> {
            if (pending.isEmpty()) return persistence::DbResult<void>::success();
            const auto saved = m_repository.replaceStatesGuarded(pending);
            if (!saved) return saved;
            // A failed or unknown COMMIT must not turn a staged baseline into
            // capture evidence. The FIFO capture job can only see these
            // confirmed owner states after processBoundary has returned.
            for (const auto &write : pending)
                m_state.machines.at(key(write.candidate.rule))->m_state = write.candidate.state;
            pending.clear(); pendingRules.clear();
            return persistence::DbResult<void>::success();
        };
        StagingRepository repository(m_repository, [&](const AlarmRuntimeWrite &write) {
            if (pending.size() == capacity || pendingRules.contains(write.candidate.rule.ruleId)) {
                const auto saved = flush(); if (!saved) return saved;
            }
            pending.append(write);
            pendingRules.insert(write.candidate.rule.ruleId);
            return persistence::DbResult<void>::success();
        });
        // StagingRepository advertises the default single-write capability,
        // so this reuses the direct boundary semantics below without nesting
        // another group. Snapshot baselines never emit live transitions.
        AlarmRuntimeProcessor processor(repository, staged);
        const auto prepared = processor.processBoundary(snapshot, rules);
        if (!prepared) return prepared;
        const auto saved = flush();
        return saved ? prepared : Result::failure(saved.error());
    }
    qsizetype changed = 0;
    for (const auto &rule : rules) {
        if(connectionAlarm(rule)||rule.kind==AlarmConditionKind::CrossPoint)continue;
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
    auto combined=processComposites(rules,{}, {},true);if(!combined)return Result::failure(combined.error());
    return Result::success(changed+combined.value());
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
        if(rule.kind==AlarmConditionKind::CrossPoint||connectionAlarm(rule))continue;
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
    using Saved = persistence::DbResult<void>;
    const bool sequential=rules.size()==1 && m_repository.maximumSequentialWrites()>1;
    const qsizetype capacity = qBound<qsizetype>(1, sequential?m_repository.maximumSequentialWrites():m_repository.maximumAtomicWrites(), MaximumAlarmAtomicWrites);
    if (capacity == 1) return processBatchDirect(batch, rules, processedTime);
    if (!batch.sessionEpoch || batch.updates.isEmpty() || batch.updates.size() > 1024
        || processedTime.nanos >= 1000000000 || !validRules(rules, batch.identity))
        return Result::failure(failure(persistence::DbErrorCode::InvalidData,
            QStringLiteral("告警实时批次或规则无效"), QStringLiteral("ALARM_BATCH_INVALID")));

    // Restore only the same persisted baselines the direct path would need.
    // An unsynchronized restored machine must remain stale after a failed live
    // input; no staged live state is installed here.
    QSet<QString> points;
    for (const auto &update : batch.updates) points.insert(update.point.pointId);
    for (const auto &rule : rules) {
        const bool affected = rule.kind == AlarmConditionKind::CrossPoint
            ? std::any_of(rule.inputs.cbegin(), rule.inputs.cend(), [&](const auto &ref) { return points.contains(ref.pointId); })
            : !connectionAlarm(rule) && points.contains(rule.pointId);
        if (affected) { auto loaded = machine(rule); if (!loaded) return Result::failure(loaded.error()); }
    }
    State staged;
    for (const auto &[identifier, machine] : m_state.machines)
        staged.machines.emplace(identifier, std::make_unique<AlarmStateMachine>(*machine));
    struct Notification { qsizetype index; AlarmTransition transition; quint64 epoch; };
    QVector<AlarmRuntimeWrite> pending;
    QVector<Notification> notifications;
    QSet<QString> pendingRules;
    pending.reserve(capacity); notifications.reserve(capacity);
    const auto flush = [&]() -> Saved {
        if (pending.isEmpty()) return Saved::success();
        const auto saved = sequential?m_repository.replaceSequenceGuarded(pending):m_repository.replaceStatesGuarded(pending);
        if (!saved) return saved;
        qsizetype notification = 0;
        for (qsizetype index = 0; index < pending.size(); ++index) {
            const auto &candidate = pending[index].candidate;
            // All affected machines were loaded above. Install each committed
            // step before its observer, preserving inhibition/intermediate
            // state semantics even when one ordered chain repeats a rule.
            m_state.machines.at(key(candidate.rule))->m_state = candidate.state;
            while (notification < notifications.size() && notifications[notification].index == index) {
                const auto &event = notifications[notification++];
                if (m_observer) m_observer(event.transition, event.epoch);
            }
        }
        pending.clear(); notifications.clear(); pendingRules.clear();
        return Saved::success();
    };
    StagingRepository repository(m_repository, [&](const AlarmRuntimeWrite &write) -> Saved {
        if (pending.size() == capacity || (!sequential && pendingRules.contains(write.candidate.rule.ruleId))) {
            const auto saved = flush(); if (!saved) return saved;
        }
        pending.append(write);
        pendingRules.insert(write.candidate.rule.ruleId);
        return Saved::success();
    });
    AlarmRuntimeProcessor processor(repository, staged, [&](const AlarmTransition &transition, quint64 epoch) {
        notifications.append({pending.size() - 1, transition, epoch});
    });
    const auto processed = processor.processBatchDirect(batch, rules, processedTime);
    // The source-generation resync decision itself contains a persisted stale
    // state. Other failures discard the uncommitted group in its entirety.
    if (!processed && processed.error().diagnosticCode != u"ALARM_RESYNC_REQUIRED") return processed;
    const auto saved = flush();
    if (!saved) return Result::failure(saved.error());
    return processed;
}
persistence::DbResult<qsizetype> AlarmRuntimeProcessor::processBatchDirect(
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
            if (connectionAlarm(rule) || rule.kind==AlarmConditionKind::CrossPoint || rule.pointId != update.point.pointId) continue;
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
        auto combined=processComposites(rules,update.point.pointId,processedTime);if(!combined)return Result::failure(combined.error());changed+=combined.value();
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
    const auto saved = persist(machine, prepared, stillCurrent,true);
    if (!saved) return Result::failure(saved.error());
    QVector<AlarmRule> currentRules;
    for(const auto &entry:m_state.machines){const auto &current=entry.second->rule();if(current.projectId==rule.projectId&&current.configRevision==rule.configRevision&&current.nodeId==rule.nodeId)currentRules.append(current);}
    auto combined=processComposites(currentRules,rule.pointId,processedTime,false,true,rule.ruleId);if(!combined)return Result::failure(combined.error());
    // Timer-driven transitions deliberately do not enter the live-input action
    // observer. Its current contract requires an actual incoming input event.
    return Result::success(true);
}
persistence::DbResult<void> AlarmRuntimeProcessor::markStale(QStringView projectId, QStringView nodeId)
{
    for (auto &[identifier, selected] : m_state.machines) {
        Q_UNUSED(identifier);
        if (selected->rule().projectId != projectId || selected->rule().nodeId != nodeId
            || connectionAlarm(selected->rule()) || !selected->state().lastPoint || (!selected->state().synchronized && selected->state().indeterminate)) continue;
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
