#include "powercommscada/project/PublicationTask.h"

#include <QRegularExpression>

namespace powercommscada::project {

bool PublicationTask::operator==(const PublicationTask &other) const
{
    return publicationId == other.publicationId && projectId == other.projectId
        && revisionId == other.revisionId && nodeId == other.nodeId
        && initiatedBy == other.initiatedBy
        && expectedActualRevision == other.expectedActualRevision
        && sourceRowVersion == other.sourceRowVersion
        && artifactRowVersion == other.artifactRowVersion
        && modelSha256 == other.modelSha256
        && activationRequired == other.activationRequired
        && status == other.status && rowVersion == other.rowVersion
        && createdAtUtc == other.createdAtUtc && updatedAtUtc == other.updatedAtUtc
        && artifactFormat == other.artifactFormat;
}

QString publicationTaskStatusName(PublicationTaskStatus status)
{
    switch (status) {
    case PublicationTaskStatus::PendingAuthorization:
        return QStringLiteral("pending_authorization");
    case PublicationTaskStatus::Preparing: return QStringLiteral("preparing");
    case PublicationTaskStatus::Prepared: return QStringLiteral("prepared");
    case PublicationTaskStatus::Activating: return QStringLiteral("activating");
    case PublicationTaskStatus::NodeAppliedPendingCommit:
        return QStringLiteral("node_applied_pending_commit");
    case PublicationTaskStatus::Completed: return QStringLiteral("completed");
    case PublicationTaskStatus::Rejected: return QStringLiteral("rejected");
    case PublicationTaskStatus::Failed: return QStringLiteral("failed");
    case PublicationTaskStatus::ActualUnknown:
        return QStringLiteral("actual_unknown");
    case PublicationTaskStatus::Expired: return QStringLiteral("expired");
    }
    return {};
}

bool parsePublicationTaskStatus(QStringView text, PublicationTaskStatus *status)
{
    if (!status) return false;
    for (const auto candidate : {PublicationTaskStatus::PendingAuthorization,
                                 PublicationTaskStatus::Preparing,
                                 PublicationTaskStatus::Prepared,
                                 PublicationTaskStatus::Activating,
                                 PublicationTaskStatus::NodeAppliedPendingCommit,
                                 PublicationTaskStatus::Completed,
                                 PublicationTaskStatus::Rejected,
                                 PublicationTaskStatus::Failed,
                                 PublicationTaskStatus::ActualUnknown,
                                 PublicationTaskStatus::Expired}) {
        if (text == publicationTaskStatusName(candidate)) {
            *status = candidate;
            return true;
        }
    }
    return false;
}

bool canTransitionPublicationTask(PublicationTaskStatus from,
                                  PublicationTaskStatus to)
{
    switch (from) {
    case PublicationTaskStatus::PendingAuthorization:
        return to == PublicationTaskStatus::Preparing
            || to == PublicationTaskStatus::Expired;
    case PublicationTaskStatus::Preparing:
        return to == PublicationTaskStatus::Prepared
            || to == PublicationTaskStatus::Rejected
            || to == PublicationTaskStatus::Failed
            || to == PublicationTaskStatus::ActualUnknown;
    case PublicationTaskStatus::Prepared:
        return to == PublicationTaskStatus::Activating
            || to == PublicationTaskStatus::Failed;
    case PublicationTaskStatus::Activating:
        return to == PublicationTaskStatus::NodeAppliedPendingCommit
            || to == PublicationTaskStatus::Rejected
            || to == PublicationTaskStatus::Failed
            || to == PublicationTaskStatus::ActualUnknown;
    case PublicationTaskStatus::NodeAppliedPendingCommit:
        return to == PublicationTaskStatus::Completed
            || to == PublicationTaskStatus::ActualUnknown;
    case PublicationTaskStatus::Completed:
    case PublicationTaskStatus::Rejected:
    case PublicationTaskStatus::Failed:
    case PublicationTaskStatus::ActualUnknown:
    case PublicationTaskStatus::Expired:
        return false;
    }
    return false;
}

bool validatePublicationTask(const PublicationTask &task, QString *error)
{
    static const QRegularExpression idPattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    const auto validId = [&](const QString &id) {
        return idPattern.match(id).hasMatch();
    };
    static const QRegularExpression digestPattern(
        QStringLiteral("^[0-9a-f]{64}$"));
    if (!validId(task.publicationId) || !validId(task.projectId)
        || !validId(task.revisionId) || !validId(task.nodeId)
        || task.nodeId == QStringLiteral("unassigned")
        || !validId(task.initiatedBy)
        || (!task.expectedActualRevision.isEmpty()
            && !validId(task.expectedActualRevision))
        || task.sourceRowVersion == 0 || task.artifactRowVersion == 0
        || task.rowVersion == 0
        || !digestPattern.match(QString::fromLatin1(task.modelSha256)).hasMatch()
        || (task.artifactFormat != QStringLiteral("legacy") && task.artifactFormat != QStringLiteral("bundle_v1"))
        || publicationTaskStatusName(task.status).isEmpty()
        || !task.createdAtUtc.isValid() || !task.updatedAtUtc.isValid()
        || task.createdAtUtc.timeSpec() != Qt::UTC
        || task.updatedAtUtc.timeSpec() != Qt::UTC
        || task.updatedAtUtc < task.createdAtUtc) {
        if (error) *error = QStringLiteral("发布任务身份、工件引用、状态、版本或时间无效");
        return false;
    }
    return true;
}

} // namespace powercommscada::project
