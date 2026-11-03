#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QString>
#include <QStringView>

namespace powercommscada::project {

enum class PublicationTaskStatus {
    PendingAuthorization,
    Preparing,
    Prepared,
    Activating,
    NodeAppliedPendingCommit,
    Completed,
    Rejected,
    Failed,
    ActualUnknown,
    Expired,
};

struct PublicationTask
{
    QString publicationId;
    QString projectId;
    QString revisionId;
    QString nodeId;
    QString initiatedBy;
    QString expectedActualRevision;
    quint64 sourceRowVersion = 0;
    quint64 artifactRowVersion = 0;
    QByteArray modelSha256;
    bool activationRequired = false;
    PublicationTaskStatus status = PublicationTaskStatus::PendingAuthorization;
    quint64 rowVersion = 1;
    QDateTime createdAtUtc;
    QDateTime updatedAtUtc;
    QString artifactFormat = QStringLiteral("legacy");

    bool operator==(const PublicationTask &other) const;
};

QString publicationTaskStatusName(PublicationTaskStatus status);
bool parsePublicationTaskStatus(QStringView text, PublicationTaskStatus *status);
bool canTransitionPublicationTask(PublicationTaskStatus from,
                                  PublicationTaskStatus to);
bool validatePublicationTask(const PublicationTask &task, QString *error = nullptr);

} // namespace powercommscada::project
