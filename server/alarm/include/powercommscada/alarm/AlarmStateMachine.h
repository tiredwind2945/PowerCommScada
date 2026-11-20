#pragma once
#include "powercommscada/identity/audit/AuditContext.h"

#include "powercommscada/alarm/AlarmRule.h"
#include "powercommscada/alarm/AlarmConnectionEvidence.h"
#include "powercommscada/alarm/AlarmCompositeEvidence.h"
#include <QJsonObject>

namespace powercommscada::alarm {

class AlarmStateMachine;

enum class AlarmInputOrigin { Live, Replay };
enum class AlarmTransitionKind { Activated, Recovered, Acknowledged };
enum class AlarmDecision {
    Prepared, DuplicateOrOld, Invalid, ContextMismatch, ResyncRequired,
    ReplayRejected, NotSynchronized, Conflict,
};

struct AlarmInput
{
    realtime::PointPartitionIdentity identity;
    quint64 sequence = 0;
    QString inputId;
    AlarmInputOrigin origin = AlarmInputOrigin::Live;
    realtime::PointState point;
};

struct AlarmTransition
{
    QString transitionId, occurrenceId;
    QString projectId, ruleId, ruleVersion, configRevision, pointId;
    AlarmTransitionKind kind = AlarmTransitionKind::Activated;
    QString inputId, operatorId;
    quint64 sequence = 0;
    realtime::PointPartitionIdentity identity;
    // Source and receive times, source generation, type and raw quality survive
    // unchanged. Snapshot installation never invents a transition.
    realtime::PointState point;
    realtime::UtcInstant processedTime;
    identity::audit::AuditContext auditContext;
    std::optional<AlarmConnectionEvidence> connection;
    std::optional<AlarmCompositeEvidence> composite;
    std::optional<QJsonObject> calculationEvidence;
    std::optional<QJsonObject> observationEvidence;
};

struct AlarmShelving
{
    QString occurrenceId, operationId, operatorId, reason;
    realtime::UtcInstant time, until;
    identity::audit::AuditContext auditContext;
    bool ruleScope = false; // Timed maintenance of this published rule.
};
bool validateAlarmShelving(const AlarmShelving &);
QJsonObject encodeAlarmShelving(const AlarmShelving &);
bool decodeAlarmShelving(const QJsonValue &, AlarmShelving *);
bool alarmShelvingActive(const AlarmShelving &, QStringView occurrenceId, realtime::UtcInstant now);

struct AlarmState
{
    quint64 rowVersion = 0;
    bool synchronized = false;
    bool active = false;
    bool acknowledged = false;
    bool indeterminate = true;
    QString occurrenceId, acknowledgedBy, acknowledgementId;
    std::optional<realtime::UtcInstant> acknowledgedTime;
    realtime::PointPartitionIdentity identity;
    quint64 lastSequence = 0;
    std::optional<realtime::PointState> lastPoint;
    std::optional<bool> pendingActive;
    std::optional<realtime::UtcInstant> pendingSince;
    std::optional<AlarmShelving> shelving;
    std::optional<AlarmConnectionEvidence> connection;
    std::optional<AlarmCompositeEvidence> composite;
    std::optional<QJsonObject> calculationEvidence;
    std::optional<QJsonObject> observationEvidence;
    std::optional<QJsonObject> coverageEvidence;
};

struct PreparedAlarmChange
{
    AlarmDecision decision = AlarmDecision::Invalid;
    quint64 expectedRowVersion = 0;
    AlarmState state;
    std::optional<AlarmTransition> transition;
private:
    friend class AlarmStateMachine;
    const AlarmStateMachine *m_owner = nullptr;
    QByteArray m_seal;
};

struct AlarmAcknowledgement
{
    QString occurrenceId, operatorId, acknowledgementId;
    realtime::UtcInstant time;
    identity::audit::AuditContext auditContext;
    std::optional<AlarmShelving> shelving; // Operator request; does not acknowledge when set.
};

// One machine per rule, owned by a single bounded worker. Preparation has no
// side effects. Persist state + transition atomically before commit(); failed
// persistence leaves the running state and sequence unchanged.
// No transport, SQL, protocol objects, timers or notification/control outputs.
class AlarmStateMachine final
{
public:
    static constexpr quint64 MaximumDelayMillis = 24ULL * 60 * 60 * 1000;
    explicit AlarmStateMachine(AlarmRule rule);
    const AlarmRule &rule() const { return m_rule; }
    const AlarmState &state() const { return m_state; }

    // Trusted complete snapshot at a continuous input boundary. Clears delay
    // timers, establishes present state, and emits no historical events.
    PreparedAlarmChange prepareBoundary(const AlarmInput &boundary) const;
    PreparedAlarmChange prepareCalculated(const QJsonObject &evidence,
        realtime::UtcInstant processedTime, bool boundary = false) const;
    PreparedAlarmChange prepareComposite(const AlarmCompositeEvidence &,const realtime::PointPartitionIdentity &,
        quint64 sequence,realtime::UtcInstant processedTime,bool boundary=false,bool elapsed=false) const;
    PreparedAlarmChange prepareConnection(const AlarmConnectionEvidence &, realtime::UtcInstant processedTime) const;
    // Only observations already accepted by the upstream continuous-stream
    // gate enter here. Other points can consume intervening source sequences;
    // an upstream gap must explicitly call prepareStale().
    PreparedAlarmChange prepareLive(const AlarmInput &input,
                                   realtime::UtcInstant processedTime) const;
    // Internal timer fence: caller proves continuous live validity and measures
    // elapsed time with a monotonic clock for this exact state row. No input
    // sequence or source/receive timestamp is manufactured. Not used by replay.
    PreparedAlarmChange prepareElapsed(quint64 expectedRowVersion,
                                       quint64 elapsedMillis,
                                       realtime::UtcInstant processedTime) const;
    // Caller must already hold latest alarm.ack authorization for this rule's
    // resource and record the operator; no client approval flag is accepted.
    PreparedAlarmChange prepareAcknowledgement(const AlarmAcknowledgement &) const;
    PreparedAlarmChange prepareShelving(const AlarmShelving &) const;
    PreparedAlarmChange prepareStale() const;
    PreparedAlarmChange prepareUnavailable(const QJsonObject &coverageEvidence) const;
    bool commit(const PreparedAlarmChange &prepared);

    // Restore only into an unused machine with the identical published rule.
    // Loaded state is always stale and pending timers are discarded.
    QByteArray checkpoint() const;
    // Serializes a sealed candidate without installing it before durable commit.
    QByteArray checkpoint(const PreparedAlarmChange &prepared) const;
    static bool decodeCheckpoint(const AlarmRule &rule, const QByteArray &bytes,
                                 AlarmState *state);
    bool restoreStale(const QByteArray &bytes);

private:
    friend class ObservationRecovery;
    friend class ObservationMonoMachine;
    friend class AlarmRuntimeProcessor;
    PreparedAlarmChange candidate() const;
    PreparedAlarmChange finish(PreparedAlarmChange prepared) const;
    bool inputMatches(const AlarmInput &) const;
    AlarmRule m_rule;
    AlarmState m_state;
};

} // namespace powercommscada::alarm
