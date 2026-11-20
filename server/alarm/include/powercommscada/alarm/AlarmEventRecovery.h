#pragma once

#include "powercommscada/alarm/AlarmStateMachine.h"
#include "powercommscada/event/IEventConsumerRepository.h"

#include <QByteArrayView>
#include <QJsonObject>
#include <functional>

namespace powercommscada::alarm {

enum class AlarmRecoveryRecordKind { Transition, Gap };
enum class AlarmRecoveryGapCode {
    InitialBaselineMissing, RuleVersionMissing, SourceChanged, OldGeneration,
    ReceiveTimeRegression, InvalidBindingOrType, QualityIndeterminate,
    IncompleteInputBoundary,
};

struct AlarmRecoveryRecord {
    QString recordId;
    event::EventStreamId stream;
    quint64 sequence = 0;
    AlarmRecoveryRecordKind kind = AlarmRecoveryRecordKind::Gap;
    std::optional<AlarmRule> rule;
    QString ruleId, ruleVersion, configRevision, pointId;
    std::optional<AlarmTransitionKind> transition;
    std::optional<AlarmRecoveryGapCode> gapCode;
    QString occurrenceId;
    QJsonObject event;
    realtime::UtcInstant processedTime;
    // Retained EventBatch input has no authenticated complete recovery boundary.
    bool complete = false;
};

struct AlarmRecoveryStoredRecord { quint64 ordinal = 0; AlarmRecoveryRecord record; };
struct AlarmRecoveryCandidate {
    event::EventConsumerCheckpoint expected;
    quint64 nextSequence = 0;
    QByteArray stateBytes;
    QVector<AlarmRecoveryRecord> records;
    qsizetype processed = 0;
};

QString alarmRecoveryGapName(AlarmRecoveryGapCode code);
bool validateAlarmRecoveryRecord(const AlarmRecoveryRecord &record);
QJsonObject encodeAlarmRecoveryRecordJson(const AlarmRecoveryRecord &record);
QByteArray encodeAlarmRecoveryRecord(const AlarmRecoveryRecord &record);
bool decodeAlarmRecoveryRecord(QByteArrayView bytes, AlarmRecoveryRecord *record);

// Pure historical reducer. It does not own or change live alarm machines,
// acknowledgement state, notifications, transport sessions or device actions.
class AlarmEventRecovery final {
public:
    using PolicyLoader = std::function<persistence::DbResult<std::optional<QVector<AlarmRule>>>(
        QStringView project, QStringView revision, QStringView node)>;
    static constexpr qsizetype MaximumInputs = 100;
    static constexpr qsizetype MaximumInputBytes = 1024 * 1024;
    static constexpr qsizetype MaximumRules = MaximumConfiguredAlarmRules;
    static constexpr qsizetype MaximumStateBytes = 64 * 1024 * 1024;
    static constexpr qsizetype MaximumRecordBytes = 128 * 1024;
    static constexpr qsizetype MaximumRecords = 25600;
    static constexpr qsizetype MaximumOutputBytes = 64 * 1024 * 1024;
    static QString consumerId() { return QStringLiteral("alarm-events-v1"); }
    static persistence::DbResult<AlarmRecoveryCandidate> prepare(
        const event::EventConsumerPage &page, const PolicyLoader &load,
        realtime::UtcInstant processedTime);
    static bool validateState(const event::EventStreamId &stream, quint64 nextSequence,
                              const QByteArray &stateBytes);
};

} // namespace powercommscada::alarm
