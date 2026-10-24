#include "powercommscada/alarm/AlarmInhibition.h"

namespace powercommscada::alarm {
QString alarmInhibitionStatusName(AlarmInhibitionStatus status)
{
    switch (status) {
    case AlarmInhibitionStatus::Allowed: return QStringLiteral("allowed");
    case AlarmInhibitionStatus::Suppressed: return QStringLiteral("suppressed");
    case AlarmInhibitionStatus::Unknown: return QStringLiteral("unknown");
    }
    return QStringLiteral("unknown");
}
AlarmInhibitionStatus evaluateAlarmInhibition(const AlarmRule &target, const AlarmState &state,
    const AlarmRule *source, const AlarmState *condition)
{
    if (!target.inhibition) return AlarmInhibitionStatus::Allowed;
    if (!source || !condition || !validateAlarmRule(target) || !validateAlarmRule(*source)
        || source->inhibition || source->kind == AlarmConditionKind::HeartbeatTimeout
        || connectionAlarm(*source) || source->kind == AlarmConditionKind::CrossPoint) return AlarmInhibitionStatus::Unknown;
    const auto &ref = *target.inhibition;
    const auto matches = [](const AlarmRule &rule, const AlarmState &value) {
        return value.identity.projectId == rule.projectId && value.identity.nodeId == rule.nodeId
            && value.identity.configRevision == rule.configRevision && value.lastPoint
            && value.lastPoint->pointId == rule.pointId && value.lastPoint->bindingId == rule.bindingId
            && value.lastPoint->channelId == rule.channelId && value.lastPoint->sourceGeneration;
    };
    if (source->projectId != target.projectId || source->configRevision != target.configRevision
        || source->nodeId != target.nodeId || source->ruleId != ref.ruleId || source->pointId != ref.pointId
        || source->bindingId != ref.bindingId || source->channelId != ref.channelId
        || !state.synchronized || !condition->synchronized || state.indeterminate || condition->indeterminate
        || !matches(target,state) || !matches(*source,*condition)
        || !state.lastPoint || !condition->lastPoint || condition->pendingActive
        || state.identity.instanceId != condition->identity.instanceId
        || state.identity.streamId != condition->identity.streamId) return AlarmInhibitionStatus::Unknown;
    const auto healthy = [](const realtime::PointState &point) {
        return point.quality.validity == realtime::Validity::Good
            && point.quality.freshness == realtime::Freshness::Fresh
            && !point.quality.test && !point.quality.substituted;
    };
    if (!healthy(*state.lastPoint) || !healthy(*condition->lastPoint)) return AlarmInhibitionStatus::Unknown;
    return condition->active ? AlarmInhibitionStatus::Suppressed : AlarmInhibitionStatus::Allowed;
}
} // namespace powercommscada::alarm
