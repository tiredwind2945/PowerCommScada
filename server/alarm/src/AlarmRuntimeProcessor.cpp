#include "powercommscada/alarm/AlarmRuntimeProcessor.h"
#include "powercommscada/alarm/ObservationMonoCheckpoint.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "powercommscada/alarm/AlarmCoverageEvidence.h"
#include "powercommscada/realtime/PointDependencyIndex.h"
#include <QJsonArray>
#include "powercommscada/alarm/ObservationRecovery.h"

#include <QCryptographicHash>
#include <QElapsedTimer>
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


template<class Call>
auto repositoryCall(qint64 *nanos, Call call)
{
    if (!nanos) return call();
    QElapsedTimer timer;
    timer.start();
    auto result = call();
    *nanos += timer.nsecsElapsed();
    return result;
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
 for(const auto &r:c.states){const auto id=key(r.rule);if(!m_state.machines.count(id))++extra;auto persisted=repositoryCall(m_repositoryNanos, [&] { return m_repository.findState(r.rule); });if(!persisted||!persisted.value()||encodeAlarmRuntimeRecord(*persisted.value())!=encodeAlarmRuntimeRecord(r))return conflict();auto machine=std::make_unique<AlarmStateMachine>(r.rule);machine->m_state=r.state;replacements.emplace(id,std::move(machine));}
 if(qsizetype(m_state.machines.size())+extra>MaximumAlarmRuntimeRules)return Out::failure(failure(persistence::DbErrorCode::CapacityExceeded,{},QStringLiteral("ALARM_RUNTIME_CAPACITY_EXCEEDED")));
 for(const auto &t:events)if(!validateAlarmTransition(t.rule,t.transition)||t.transition.identity.streamId!=c.streamId||t.transition.sequence>=c.nextSequence)return conflict();if(!current())return conflict();for(auto &[id,machine]:replacements)m_state.machines.insert_or_assign(id,std::move(machine));if(m_observer&&epoch)for(const auto &t:events){if(!current())break;m_observer(t.transition,epoch);}return Out::success();
}
persistence::DbResult<void> AlarmRuntimeProcessor::adoptCommittedInstallationCurrent(const ObservationRecoveryInstallation &receipt,const Authorize &authorized){
 using Out=persistence::DbResult<void>;const auto invalid=[](){return Out::failure(failure(persistence::DbErrorCode::Conflict,QStringLiteral("原安装已经提交，当前持久状态尚未完成装载"),QStringLiteral("OBSERVATION_INSTALL_CURRENT_ADOPTION_UNCONFIRMED")));};
 if(!authorized||!authorized()||encodeObservationRecoveryInstallation(receipt).isEmpty())return invalid();std::map<QString,std::unique_ptr<AlarmStateMachine>> staged;
 for(const auto &old:receipt.states){const auto current=repositoryCall(m_repositoryNanos, [&] { return m_repository.findState(old.rule); });if(!current||!current.value()||!validateAlarmRuntimeRecord(*current.value())||alarmRuleFingerprint(current.value()->rule)!=alarmRuleFingerprint(old.rule)||current.value()->state.rowVersion<old.state.rowVersion)return invalid();auto machine=std::make_unique<AlarmStateMachine>(current.value()->rule);machine->m_state=current.value()->state;staged.emplace(key(old.rule),std::move(machine));}
 size_t additions=0;for(const auto &[id,machine]:staged)if(!m_state.machines.count(id))++additions;if(additions>size_t(MaximumAlarmRuntimeRules)||m_state.machines.size()>size_t(MaximumAlarmRuntimeRules)-additions)return Out::failure(failure(persistence::DbErrorCode::CapacityExceeded,{},QStringLiteral("OBSERVATION_INSTALL_RUNTIME_CAPACITY")));
 if(!authorized())return invalid();for(auto &[id,machine]:staged)m_state.machines.insert_or_assign(id,std::move(machine));return Out::success();
}
persistence::DbResult<void> AlarmRuntimeProcessor::adoptRecoveryInstallation(const ObservationRecoveryInstallation &receipt,const Authorize &authorized){
    using Out=persistence::DbResult<void>;
    const auto invalid=[](){return Out::failure(failure(persistence::DbErrorCode::Conflict,QStringLiteral("恢复安装收据与当前持久状态不一致"),QStringLiteral("OBSERVATION_INSTALL_ADOPTION_CONFLICT")));};
    if(!authorized||!authorized()||encodeObservationRecoveryInstallation(receipt).isEmpty())return invalid();
    std::map<QString,std::unique_ptr<AlarmStateMachine>> staged;
    for(const auto &r:receipt.states){const auto current=repositoryCall(m_repositoryNanos, [&] { return m_repository.findState(r.rule); });if(!current||!current.value()||encodeAlarmRuntimeRecord(*current.value())!=encodeAlarmRuntimeRecord(r))return invalid();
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
            QStringLiteral("告警运行规则超过 10000 条上限"), QStringLiteral("ALARM_RUNTIME_RULE_LIMIT")));
    auto loaded = repositoryCall(m_repositoryNanos, [&] { return m_repository.findState(rule); });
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
    const auto saved = repositoryCall(m_repositoryNanos, [&] { return m_repository.replaceStateGuarded(candidate, prepared.expectedRowVersion, prepared.transition,authorize); });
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
        QJsonObject unavailable; QSet<QString> missing;
        for(const auto &ref:rule.inputs){
            auto sourceRule=rule;sourceRule.ruleId=ref.ruleId;const auto found=m_state.machines.find(key(sourceRule));
            if(found!=m_state.machines.end()&&!actualFingerprints.contains(ref.ruleId))actualFingerprints.insert(ref.ruleId,alarmRuleFingerprint(found->second->rule()));
            if(found==m_state.machines.end()||!trustedFingerprints.contains(ref.ruleId)||trustedFingerprints.value(ref.ruleId)!=actualFingerprints.value(ref.ruleId))
                return R::failure(failure(persistence::DbErrorCode::Conflict,QStringLiteral("跨点组合缺少当前来源规则"),QStringLiteral("ALARM_COMPOSITE_SOURCE_MISSING")));
            const auto &source=*found->second;
            if (source.state().coverageEvidence) {
                const auto &coverage = *source.state().coverageEvidence;
                if (unavailable.isEmpty()) unavailable = coverage;
                else if (unavailable["identity"] != coverage["identity"]
                    || unavailable["sessionEpoch"] != coverage["sessionEpoch"]
                    || unavailable["catalogSha256"] != coverage["catalogSha256"])
                    return R::failure(failure(persistence::DbErrorCode::Conflict, {}, QStringLiteral("ALARM_COVERAGE_CONTEXT_MISMATCH")));
                for (const auto &id : coverage["pointIds"].toArray()) missing.insert(id.toString());
                if (coverage["sequence"].toString().toULongLong() > unavailable["sequence"].toString().toULongLong())
                    unavailable["sequence"] = coverage["sequence"];
            }
            if(evidence.operands.isEmpty())identity=source.state().identity;
            sequence=qMax(sequence,source.state().lastSequence);evidence.operands.append({source.rule(),source.checkpoint()});
            if(evidence.triggerRuleId.isEmpty()&&(boundary||(timed?ref.ruleId==triggerRule:ref.pointId==point)))evidence.triggerRuleId=ref.ruleId;
        }
        auto selected=machine(rule);if(!selected)return R::failure(selected.error());
        if (!unavailable.isEmpty()) {
            auto ids = missing.values(); ids.sort(); QJsonArray points;
            for (const auto &id : ids) points.append(id);
            unavailable["pointIds"] = points;
            const auto prepared = selected.value()->prepareUnavailable(unavailable);
            if (prepared.decision == AlarmDecision::DuplicateOrOld) continue;
            const auto saved = persist(*selected.value(), prepared);
            if (!saved) return R::failure(saved.error());
            ++count; continue;
        }
        const auto prepared=selected.value()->prepareComposite(evidence,identity,sequence,processed,
            boundary || bool(selected.value()->state().coverageEvidence),timed);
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
        staged.coveragePlans = m_state.coveragePlans;
        staged.coverageInputs = m_state.coverageInputs;
        for (const auto &[identifier, machine] : m_state.machines)
            staged.machines.emplace(identifier, std::make_unique<AlarmStateMachine>(*machine));
        QVector<AlarmRuntimeWrite> pending;
        QSet<QString> pendingRules;
        pending.reserve(capacity);
        const auto flush = [&]() -> persistence::DbResult<void> {
            if (pending.isEmpty()) return persistence::DbResult<void>::success();
            const auto saved = repositoryCall(m_repositoryNanos, [&] { return m_repository.replaceStatesGuarded(pending); });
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
        if (saved) {m_state.coveragePlans = std::move(staged.coveragePlans);m_state.coverageInputs=std::move(staged.coverageInputs);}
        return saved ? prepared : Result::failure(saved.error());
    }
    std::optional<realtime::PointDependencyIndex> dependencies;
    if (snapshot.coverage) {
        QVector<realtime::PointDependencyConsumer> consumers;
        for (const auto &rule : rules) {
            if (connectionAlarm(rule)) continue;
            realtime::PointDependencyConsumer consumer; consumer.id = rule.ruleId;
            if (rule.kind == AlarmConditionKind::CrossPoint) {
                for (const auto &input : rule.inputs) consumer.dependencies.append(input.ruleId);
            } else consumer.sources.append({rule.nodeId, rule.pointId});
            if (rule.inhibition) consumer.dependencies.append(rule.inhibition->ruleId);
            consumers.append(std::move(consumer));
        }
        dependencies = realtime::PointDependencyIndex::build(snapshot.identity.projectId, snapshot.identity.configRevision,
            consumers, {MaximumAlarmRuntimeRules, 100000, 128, 1048576, 64});
        if (!dependencies) return Result::failure(failure(persistence::DbErrorCode::InvalidData, {}, QStringLiteral("ALARM_COVERAGE_DEPENDENCIES_INVALID")));
        auto plan = std::make_shared<CoveragePlan>();
        plan->index = *dependencies; plan->catalogDigest = snapshot.coverage->catalogDigest;
        plan->instanceId = snapshot.identity.instanceId; plan->streamId = snapshot.identity.streamId;
        plan->sessionEpoch = snapshot.sessionEpoch;
        for(const auto &entry:snapshot.coverage->entries){
            plan->channelPoints[entry.binding.channelId].insert(entry.binding.pointId);
            plan->bindingPoints[entry.binding.bindingId].insert(entry.binding.pointId);
        }
        for (const auto &rule : rules) {
            if (connectionAlarm(rule)) continue;
            plan->rules.insert(rule.ruleId, rule);
            for (const auto &source : plan->index.sources(rule.ruleId))
                plan->observedPoints.insert(source.pointId);
        }
        m_state.coveragePlans.insert(snapshot.identity.projectId + QChar(0x1f) + snapshot.identity.nodeId, std::move(plan));
        m_state.coverageInputs.insert(snapshot.identity.projectId+QChar(0x1f)+snapshot.identity.nodeId,validator.fork());
    } else {
        m_state.coveragePlans.remove(snapshot.identity.projectId + QChar(0x1f) + snapshot.identity.nodeId);
        m_state.coverageInputs.remove(snapshot.identity.projectId + QChar(0x1f) + snapshot.identity.nodeId);
    }
    qsizetype changed = 0;
    for (const auto &rule : rules) {
        if(connectionAlarm(rule)||rule.kind==AlarmConditionKind::CrossPoint)continue;
        if (dependencies) {
            QStringList missing;
            for (const auto &source : dependencies->sources(rule.ruleId)) {
                const auto entry = snapshot.coverage->entries.constFind(source.pointId);
                if (entry == snapshot.coverage->entries.cend()) return Result::failure(failure(
                    persistence::DbErrorCode::InvalidData, {}, QStringLiteral("ALARM_COVERAGE_POINT_NOT_PUBLISHED")));
                if (entry->availability != realtime::PointAvailability::Current) missing.append(source.pointId);
            }
            if (!missing.isEmpty()) {
                auto selected = machine(rule); if (!selected) return Result::failure(selected.error());
                const auto prepared = selected.value()->prepareUnavailable(alarmCoverageEvidence(snapshot, missing));
                if (prepared.decision == AlarmDecision::DuplicateOrOld) continue;
                const auto saved = persist(*selected.value(), prepared); if (!saved) return Result::failure(saved.error());
                ++changed; continue;
            }
        }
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
persistence::DbResult<qsizetype> AlarmRuntimeProcessor::processEvidence(
    const realtime::PointEvidenceBatch &batch,const QVector<AlarmRule> &rules,realtime::UtcInstant processedTime)
{
    using Result=persistence::DbResult<qsizetype>;
    m_advancedUnrelatedEvidence=false;
    const auto source=batch.identity.projectId+QChar(0x1f)+batch.identity.nodeId;
    const auto plan=m_state.coveragePlans.value(source);
    const auto input=m_state.coverageInputs.value(source);
    const auto reject=[&]{if(input)input->markStale();return Result::failure(failure(persistence::DbErrorCode::Conflict,{},QStringLiteral("ALARM_COVERAGE_INPUT_INVALID")));};
    if(!plan||!input||processedTime.nanos>=1000000000||!validRules(rules,batch.identity))return reject();
    QHash<QString,QByteArray> expected;
    for(const auto &rule:rules)if(!connectionAlarm(rule))expected.insert(rule.ruleId,alarmRuleFingerprint(rule));
    if(expected.size()!=plan->rules.size())return reject();
    for(const auto &rule:plan->rules)if(expected.value(rule.ruleId)!=alarmRuleFingerprint(rule))return reject();
    // Pure observations outside the dependency graph still have to pass all
    // evidence checks and advance the partition. applyEvidence is atomic and
    // copies each changed page once, including for an empty rule directory.
    const auto unrelated = [&](const auto &change) {
        return change.kind == realtime::PointEvidenceKind::Observation
            && !plan->observedPoints.contains(change.scopeId);
    };
    if (std::all_of(batch.changes.cbegin(), batch.changes.cend(), unrelated)) {
        if (!input->applyEvidence(batch)) return reject();
        m_advancedUnrelatedEvidence=true;
        return Result::success(0);
    }

    // With independent rules a pure observation cannot change availability
    // or source generation (applyEvidence verifies both for every sample).
    // Advance the cursor once and reuse the bounded transaction groups. The
    // machine still consumes every original observation, never the final view.
    const bool independent=std::none_of(rules.cbegin(),rules.cend(),[](const auto &rule) {
        return rule.kind==AlarmConditionKind::CrossPoint || rule.inhibition;
    });
    if (independent && std::all_of(batch.changes.cbegin(),batch.changes.cend(),[](const auto &change) {
            return change.kind==realtime::PointEvidenceKind::Observation;
        })) {
        if (!input->applyEvidence(batch)) return reject();
        realtime::PointPartitionBatch observations{batch.identity,batch.sessionEpoch,{}};
        observations.updates.reserve(batch.changes.size());
        for (const auto &change:batch.changes)
            if (!unrelated(change)) observations.updates.append({change.sequence,*change.observation});
        const auto saved=processValidatedBatch(observations,rules,processedTime);
        if (!saved) input->markStale();
        return saved;
    }

    // Validate every record before writing the first runtime row. The fork
    // shares immutable pages and their existing budget; it is not a snapshot
    // reserialization or a source of fabricated observations.
    auto validated=input->fork();
    if(!validated->applyEvidence(batch))return reject();
    validated.reset();
    qsizetype changed=0;
    realtime::PointEvidenceBatch pending{batch.identity, batch.sessionEpoch, batch.catalogDigest, {}};
    for(const auto &change:batch.changes){
        // Adjacent irrelevant observations can advance together. Flush before
        // every lifecycle boundary and evaluate each relevant sample at its
        // own sequence, even for multiple same-time reversals of one point.
        if (unrelated(change)) {
            pending.changes.append(change);
            continue;
        }
        if (!pending.changes.isEmpty()) {
            if (!input->applyEvidence(pending)) return reject();
            pending.changes.clear();
        }
        QSet<QString> affected;
        if(change.kind==realtime::PointEvidenceKind::ChannelUnavailable)affected=plan->channelPoints.value(change.scopeId);
        else affected.insert(change.scopeId);
        if(change.kind==realtime::PointEvidenceKind::Baseline&&change.observation
            &&change.observation->sourceGeneration>input->readView().sourceGenerations().value(change.observation->bindingId))
            affected.unite(plan->bindingPoints.value(change.observation->bindingId));
        if(!input->applyEvidence({batch.identity,batch.sessionEpoch,batch.catalogDigest,{change}}))return reject();
        const auto result=change.kind==realtime::PointEvidenceKind::Observation
            ?processValidatedBatch({batch.identity,batch.sessionEpoch,{{change.sequence,*change.observation}}},rules,processedTime)
            :processCoverageBoundary(input->readView(),affected);
        if(!result){input->markStale();return Result::failure(result.error());}
        changed+=result.value();
    }
    if (!pending.changes.isEmpty() && !input->applyEvidence(pending)) return reject();
    return Result::success(changed);
}
persistence::DbResult<qsizetype> AlarmRuntimeProcessor::processCoverageBoundary(
    const realtime::PointPartitionView &view, const QSet<QString> &changedPointIds)
{
    using Result = persistence::DbResult<qsizetype>;
    const auto reject = [&] { return Result::failure(failure(persistence::DbErrorCode::Conflict,
        {}, QStringLiteral("ALARM_COVERAGE_BOUNDARY_INVALID"))); };
    if (!view || view.availability() != realtime::PartitionAvailability::Current || !view.nextSequence()
        || view.sequenceExhausted() || changedPointIds.size() > realtime::PointPartitionStore::MaximumPoints) return reject();
    const auto plan = m_state.coveragePlans.value(view.identity().projectId + QChar(0x1f) + view.identity().nodeId);
    if (!plan || view.catalogDigest() != plan->catalogDigest || view.identity().configRevision != plan->index.revisionId()
        || view.identity().instanceId != plan->instanceId || view.identity().streamId != plan->streamId
        || view.sessionEpoch() != plan->sessionEpoch) return reject();
    QSet<realtime::PointDependencySource> sources;
    for (const auto &id : changedPointIds) {
        if (!view.evidence(id)) return reject();
        sources.insert({view.identity().nodeId, id});
    }
    const auto affected = plan->index.affected(sources);
    QStringList ordinary, composites;
    for (const auto &id : affected) {
        const auto found = plan->rules.constFind(id);
        if (found == plan->rules.cend()) return reject();
        (found->kind == AlarmConditionKind::CrossPoint ? composites : ordinary).append(id);
    }
    ordinary.sort(); composites.sort(); ordinary.append(composites);
    qsizetype changed = 0;
    for (const auto &id : ordinary) {
        const auto &rule = plan->rules.constFind(id).value();
        auto selected = machine(rule); if (!selected) return Result::failure(selected.error());
        QStringList missing;
        for (const auto &source : plan->index.sources(id)) {
            const auto evidence = view.evidence(source.pointId);
            if (!evidence) return reject();
            if (!evidence->available()) missing.append(source.pointId);
        }
        PreparedAlarmChange prepared;
        if (!missing.isEmpty()) prepared = selected.value()->prepareUnavailable(alarmCoverageEvidence(view, missing));
        else if (rule.kind != AlarmConditionKind::CrossPoint) {
            const auto point = view.point(rule.pointId); if (!point) return reject();
            const auto sequence = view.nextSequence() - 1;
            prepared = selected.value()->prepareBoundary({view.identity(), sequence,
                inputId(view.identity(), sequence, rule.pointId), AlarmInputOrigin::Live, *point});
        } else {
            AlarmCompositeEvidence evidence; quint64 sequence = 0;
            for (const auto &ref : rule.inputs) {
                const auto source = plan->rules.constFind(ref.ruleId);
                if (source == plan->rules.cend()) return reject();
                const auto machine = m_state.machines.find(key(*source));
                if (machine == m_state.machines.end()) return reject();
                const auto checkpoint = machine->second->checkpoint(); if (checkpoint.isEmpty()) return reject();
                evidence.operands.append({*source, checkpoint});
                sequence = qMax(sequence, machine->second->state().lastSequence);
                if (evidence.triggerRuleId.isEmpty()) evidence.triggerRuleId = ref.ruleId;
            }
            prepared = selected.value()->prepareComposite(evidence, view.identity(), sequence, {}, true);
        }
        if (prepared.decision == AlarmDecision::DuplicateOrOld) continue;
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
        if(rule.kind==AlarmConditionKind::CrossPoint||connectionAlarm(rule))continue;
        const auto found = m_state.machines.find(key(rule));
        const auto point = snapshot.points.constFind(rule.pointId);
        if(snapshot.coverage&&found!=m_state.machines.cend()&&found->second->state().coverageEvidence){
            const auto &state=found->second->state();QStringList unavailable;
            for(const auto &id:state.coverageEvidence->value("pointIds").toArray())unavailable.append(id.toString());
            const auto expected=alarmCoverageEvidence(snapshot,unavailable);
            auto frozen=record(*found->second);
            if(expected.isEmpty()||expected!=*state.coverageEvidence||alarmRuleFingerprint(frozen.rule)!=alarmRuleFingerprint(rule)||!validateAlarmRuntimeRecord(frozen))
                return Result::failure(failure(persistence::DbErrorCode::Conflict,{},QStringLiteral("ALARM_CAPTURE_COVERAGE_CHANGED")));
            records.append(std::move(frozen));continue;
        }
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
        auto expected = snapshot; expected.coverage.reset(); expected.points.clear(); expected.sourceGenerations.clear();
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

    return processValidatedBatch(batch, rules, processedTime);
}
persistence::DbResult<qsizetype> AlarmRuntimeProcessor::processValidatedBatch(
    const realtime::PointPartitionBatch &batch, const QVector<AlarmRule> &rules, realtime::UtcInstant processedTime)
{
    using Result = persistence::DbResult<qsizetype>;
    using Saved = persistence::DbResult<void>;
    const bool sequential=rules.size()==1 && m_repository.maximumSequentialWrites()>1;
    const qsizetype capacity = qBound<qsizetype>(1, sequential?m_repository.maximumSequentialWrites():m_repository.maximumAtomicWrites(), MaximumAlarmAtomicWrites);
    if (capacity == 1) return processBatchDirect(batch, rules, processedTime);

    // Restore only the same persisted baselines the direct path would need.
    // An unsynchronized restored machine must remain stale after a failed live
    // input; no staged live state is installed here.
    QSet<QString> points, touched;
    for (const auto &update : batch.updates) points.insert(update.point.pointId);
    for (const auto &rule : rules) {
        const bool affected = rule.kind == AlarmConditionKind::CrossPoint
            ? std::any_of(rule.inputs.cbegin(), rule.inputs.cend(), [&](const auto &ref) { return points.contains(ref.pointId); })
            : !connectionAlarm(rule) && points.contains(rule.pointId);
        if (!affected) continue;
        auto loaded = machine(rule);
        if (!loaded) return Result::failure(loaded.error());
        touched.insert(key(rule));
        // A composite reads every operand, including unchanged ones. Inhibition
        // is checked by the observer against the committed state at each step.
        for (const auto &ref : rule.inputs)
            touched.insert(rule.projectId + QChar(0x1f) + rule.configRevision + QChar(0x1f) + ref.ruleId);
    }
    State staged;
    staged.coveragePlans=m_state.coveragePlans;
    staged.coverageInputs=m_state.coverageInputs;
    for (const auto &identifier : touched) {
        const auto found = m_state.machines.find(identifier);
        if (found != m_state.machines.end())
            staged.machines.emplace(identifier, std::make_unique<AlarmStateMachine>(*found->second));
    }
    struct Notification { qsizetype index; AlarmTransition transition; quint64 epoch; };
    QVector<AlarmRuntimeWrite> pending;
    QVector<Notification> notifications;
    QSet<QString> pendingRules;
    pending.reserve(capacity); notifications.reserve(capacity);
    const auto flush = [&]() -> Saved {
        if (pending.isEmpty()) return Saved::success();
        const auto saved = repositoryCall(m_repositoryNanos, [&] { return sequential?m_repository.replaceSequenceGuarded(pending):m_repository.replaceStatesGuarded(pending); });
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
    qsizetype changed = 0;
    for (const auto &update : batch.updates) {
        for (const auto &rule : rules) {
            if (connectionAlarm(rule) || rule.kind==AlarmConditionKind::CrossPoint || rule.pointId != update.point.pointId) continue;
            auto selected = machine(rule); if (!selected) return Result::failure(selected.error());
            const auto source=batch.identity.projectId+QChar(0x1f)+batch.identity.nodeId;
            const auto plan=m_state.coveragePlans.value(source);
            const auto coverage=m_state.coverageInputs.value(source);
            if(plan&&coverage){
                const auto view=coverage->readView();QStringList missing;
                for(const auto &dependency:plan->index.sources(rule.ruleId)){
                    const auto evidence=view.evidence(dependency.pointId);
                    if(!evidence||!evidence->available())missing.append(dependency.pointId);
                }
                if(!missing.isEmpty()){
                    const auto prepared=selected.value()->prepareUnavailable(alarmCoverageEvidence(view,missing));
                    if(prepared.decision!=AlarmDecision::DuplicateOrOld){const auto saved=persist(*selected.value(),prepared);if(!saved)return Result::failure(saved.error());++changed;}
                    continue;
                }
            }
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
    const auto coverage=m_state.coverageInputs.value(projectId.toString()+QChar(0x1f)+nodeId);
    if(coverage)coverage->markStale();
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
