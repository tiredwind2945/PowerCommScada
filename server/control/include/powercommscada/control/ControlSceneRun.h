#pragma once
#include "powercommscada/control/Control.h"

namespace powercommscada::control {
// Domain model only. No repository, runtime scheduler or production API is wired.
inline constexpr qsizetype MaximumControlSceneRunBytes=768*1024;
inline constexpr int MaximumPendingControlSceneRuns=16;
enum class ControlRunStatus { AwaitingApproval,Ready,Running,Completed,Stopped,Interrupted,Rejected,Expired,ResultUnknown };
enum class ControlRunStepStatus { Pending,Prepared,Sent,Completed,Rejected,Unknown,Cancelled };
struct ControlRunStepRecord {
    QString commandId;
    ControlRunStepStatus status=ControlRunStepStatus::Pending;
    quint64 commandRowVersion=0;
};
struct ControlSceneRun {
    QString runId;
    // One scene and only the targets referenced by its steps, in frozen order.
    ControlTargetSet frozen;
    ControlActor actor,approver,stopActor;
    QByteArray dependencySha256,manifestSha256;
    QDateTime createdAtUtc,updatedAtUtc,approvedAtUtc,startedAtUtc,deadlineUtc,stopRequestedAtUtc;
    QVector<ControlRunStepRecord> steps;
    ControlRunStatus status=ControlRunStatus::AwaitingApproval;
    quint64 rowVersion=1;
    QString reasonCode;
    bool archived=false;
};
QString controlRunStatusName(ControlRunStatus);
QString controlRunStepStatusName(ControlRunStepStatus);
bool controlRunTerminal(ControlRunStatus);
bool controlRunApprovalRequired(const ControlSceneRun &);
QJsonObject controlRunManifestToJson(const ControlSceneRun &);
QByteArray controlRunManifestDigest(const ControlSceneRun &);
QJsonObject controlSceneRunToJson(const ControlSceneRun &);
bool decodeControlSceneRun(QByteArrayView,ControlSceneRun *);
bool validateControlSceneRun(const ControlSceneRun &);
bool controlSceneRunTransitionAllowed(const ControlSceneRun &,const ControlSceneRun &);
std::optional<ControlSceneRun> freezeControlSceneRun(ControlTargetSet frozen,QString runId,
    ControlActor actor,QByteArray dependencySha256,const QDateTime &nowUtc);
ControlSceneRun interruptControlSceneRun(ControlSceneRun,const QDateTime &nowUtc);
}
