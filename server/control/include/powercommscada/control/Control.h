#pragma once

#include "powercommscada/identity/audit/AuditContext.h"
#include <QByteArray>
#include <QByteArrayView>
#include <QDateTime>
#include <QJsonObject>
#include <QString>
#include <QStringView>
#include <QVector>
#include <optional>
#include "powercommscada/realtime/PointPartitionStore.h"
#include "powercommscada/control/ControlOperation.h"
#include <powercomm/controlwire/ForwardControlCapacity.h>

namespace powercommscada::control {
using namespace PowerComm::ControlWire;

inline constexpr qsizetype MaximumControlTargets = 64;
inline constexpr qsizetype MaximumControlTargetSetBytes = 128 * 1024;
inline constexpr qsizetype MaximumControlCommandBytes = 32 * 1024;
inline constexpr int MaximumPendingControlCommands = 16;
inline constexpr int MaximumControlDeadlineSeconds = 300;

enum class ControlAction { Open, Close, Start, Stop, Setpoint, Mode, Raise, Lower };
enum class ControlParameterType { None, Boolean, Int64, Decimal, Enumeration };
enum class ControlStatus {
    AwaitingApproval, Ready, Dispatching, Sent, ProtocolCompleted,
    FeedbackVerified, Rejected, Expired, Cancelled, ResultUnknown
};

struct ControlParameter {
    ControlParameterType type = ControlParameterType::None;
    QString value;
    bool operator==(const ControlParameter &other) const
    { return type == other.type && value == other.value; }
};

struct ControlPermissive {
    QString role, pointId, bindingId, sourceGeneration;
    bool expectedValue = false;
    QString nodeId;
    std::optional<ControlPredicate> predicate;
    int maximumAgeMillis=0;
    bool automaticOnly = false;
};

struct ControlFeedback {
    QString pointId, bindingId, sourceGeneration;
    bool expectedValue = false;
    int timeoutMillis = 5000;
    std::optional<ControlPredicate> predicate;
    bool parameterRelative=false;
};
struct ControlFeedbackEvidence {
    QDateTime armedAtUtc, protocolCompletedAtUtc, deadlineUtc;
    QString streamId;
    realtime::UtcInstant baselineReceived;
    QJsonObject sample;
};
struct ControlProtocol {
    QString channelId;
    int commonAddress = 1;
    int ioa = 0;
    bool close = false;
    std::optional<ControlEncoding> encoding;
    bool selectBeforeExecute=true;
};
struct ControlTarget {
    QString targetId;
    QString equipmentId;
    QString nodeId;
    QString pointId;
    QString targetBindingId;
    ControlAction action = ControlAction::Open;
    ControlParameterType parameterType = ControlParameterType::None;
    QString minimum;
    QString maximum;
    bool approvalRequired = true;
    QString configRevision;
    QString sourceGeneration;
    bool enabled = false;
    QString executionMode = QStringLiteral("simulation");
    QVector<ControlPermissive> permissives;
    std::optional<ControlFeedback> feedback;
    std::optional<ControlProtocol> protocolControl;
    std::optional<ControlOperation> operation;
};

struct ControlSceneStep { QString targetId; ControlParameter parameter; };
struct ControlSceneTrigger {
    QString kind, systemId, nodeId, pointId, bindingId, ruleId, value;
};
struct ControlScene {
    QString sceneId;
    QString name;
    bool enabled = false;
    QVector<ControlSceneStep> steps;
    std::optional<ControlSceneTrigger> trigger;
    int durationSeconds=300;
};
struct ControlTargetSet {
    QString projectId;
    QString revisionId;
    quint64 rowVersion = 0;
    quint64 revisionRowVersion = 0;
    QVector<ControlTarget> targets;
    // Transient server-derived context; never part of the configuration JSON.
    identity::audit::AuditContext auditContext;
    QVector<ControlScene> scenes;
    int schemaVersion=1;
};

struct ControlActor {
    QString actorId;
    QString sessionId;
    quint64 authzVersion = 0;
    bool system = false;
};

struct ControlCommand {
    QString projectId;
    QString commandId;
    QString idempotencyKey;
    ControlTarget target;
    ControlParameter parameter;
    ControlActor actor;
    ControlActor approver;
    QByteArray requestSha256;
    QDateTime deadlineUtc;
    QDateTime createdAtUtc;
    QDateTime updatedAtUtc;
    QDateTime approvedAtUtc;
    quint64 executionGeneration = 0;
    quint64 rowVersion = 1;
    ControlStatus status = ControlStatus::AwaitingApproval;
    QString reasonCode;
    // Backup history never regains execution eligibility, even if status is Ready.
    bool archived = false;
    std::optional<ControlFeedbackEvidence> feedbackEvidence;
    QString auditActorId;
    identity::audit::AuditContext auditContext;
};

struct ControlRequest {
    QString projectId;
    QString commandId;
    QString idempotencyKey;
    QString targetId;
    ControlParameter parameter;
    QString configRevision;
    QString sourceGeneration;
    QDateTime deadlineUtc;
    bool sceneValidated = false; // Internal only; never accepted from HTTP.
    std::optional<ControlAction> expectedAction; // Internal ingress guard; not a client field.
    std::optional<QString> expectedEngineeringUnit; // Published upstream route, never wire metadata.
    bool rejectReplay = false; // Authenticated ingress requires a fresh durable operation.
    bool requireIndependentApproval = false; // Gateway policy; never a wire flag.
};

struct ControlRuntimeState {
    QString configRevision;
    QString sourceGeneration;
    quint64 sessionEpoch = 0;
    bool current = false;
    bool goodQuality = false;
    bool nodeOnline = false;
    bool supportsSimulation = false;
    bool supportsAutomaticSimulation = false;
    std::optional<realtime::PointState> observation;
    QString streamId;
    bool feedbackMonitoring = true; // Host overrides false when observation pipeline is unavailable.
    bool supportsProtocol = false; // Both protocol execution and context capabilities negotiated.
    bool supportsProtocolFeedback = false; // Explicit protocol-feedback capability, never inferred from simulation.
    bool supportsProtocolScenes = false;
    bool supportsAutomaticProtocol = false;
    bool supportsForwardFloatSetpoint = false; // Explicit local relay admission and downstream capability.
    bool supportsManagedDirect = false; // Independently negotiated on the managed node session.
    bool supportsManagedFloatSetpoint = false; // Negotiated on the authenticated managed node session.
};

// Structural predicate only; caller still enforces published target, auth, and capabilities.
bool isManagedHumanFloatSetpoint(const ControlCommand &command);
bool isManagedHumanDirect(const ControlCommand &command);
QString controlActionName(ControlAction value);
QString controlParameterTypeName(ControlParameterType value);
QString controlStatusName(ControlStatus value);
bool parseControlAction(QStringView text, ControlAction *out);
bool parseControlParameterType(QStringView text, ControlParameterType *out);
bool parseControlStatus(QStringView text, ControlStatus *out);
bool isControlIdentifier(QStringView text);
bool controlStatusTerminal(ControlStatus status);
bool controlTransitionAllowed(ControlStatus previous, ControlStatus next);
bool controlEvidenceTransitionAllowed(const ControlCommand &previous, const ControlCommand &next);
bool validateControlTarget(const ControlTarget &target, QString *error = nullptr);
bool decodeControlTarget(const QJsonObject &,ControlTarget *,QString *error=nullptr);
bool validateControlParameter(const ControlParameter &parameter, const ControlTarget &target,
                              QString *error = nullptr);
// Exact finite decimal comparison; input <=64 characters, exponent in [-308,308].
bool compareControlDecimals(QStringView left, QStringView right, int *comparison);
bool validateLocalForwardControlCapacity(const ControlTargetSet &);
bool validateControlTargetSet(const ControlTargetSet &set, QString *error = nullptr);
// Execution subset only; unsupported/legacy scene configurations remain readable.
bool supportedProtocolControlScene(const ControlTargetSet &, const ControlScene &);
QString controlSceneCommandId(QStringView sceneId, QStringView runId, int stepIndex,int schemaVersion=1);
bool validateControlCommand(const ControlCommand &command, QString *error = nullptr);
QJsonObject controlTargetToJson(const ControlTarget &target);
QJsonObject controlTargetSetToJson(const ControlTargetSet &set);
QJsonObject controlCommandToJson(const ControlCommand &command);
QByteArray encodeControlTargetSet(const ControlTargetSet &set);
bool decodeControlTargetSet(QByteArrayView payload, ControlTargetSet *out, QString *error = nullptr);
QByteArray encodeControlCommand(const ControlCommand &command);
bool decodeControlCommand(QByteArrayView payload, ControlCommand *out, QString *error = nullptr);
// Binds full immutable target, typed parameters, actor, deadline and idempotency identity.
QByteArray controlCommandDigest(const ControlCommand &command);
bool sameControlCommandIdentity(const ControlCommand &previous, const ControlCommand &next);

} // namespace powercommscada::control
