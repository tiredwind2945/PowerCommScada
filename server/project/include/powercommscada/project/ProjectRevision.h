#pragma once

#include <QDateTime>
#include <QByteArray>
#include <QByteArrayView>
#include <QString>
#include <QStringView>

class QJsonObject;

namespace powercommscada::project {

// Base64 must fit in the 64 MiB single-frame publication and backup record.
inline constexpr qsizetype MaximumForwardRuntimeModelBytes = 47 * 1024 * 1024;
inline constexpr qsizetype MaximumForwardRuntimeModelRecordBytes =
    ((MaximumForwardRuntimeModelBytes + 2) / 3) * 4 + 64 * 1024;

enum class ProjectRevisionStatus
{
    Draft,
    Published,
};

struct ProjectRevision
{
    QString revisionId;
    QString projectId;
    QString basedOnRevisionId;
    quint64 revisionNumber = 0;
    ProjectRevisionStatus status = ProjectRevisionStatus::Draft;
    QString changeNote;
    quint64 rowVersion = 1;
    QByteArray forwardRuntimeModelJson;
    QByteArray forwardRuntimeModelSha256;
    quint64 forwardRuntimeSourceRowVersion = 0;
    QDateTime createdAtUtc;
    QDateTime updatedAtUtc;

    bool operator==(const ProjectRevision &other) const;
    bool hasCurrentForwardRuntimeArtifact() const;
};

bool validateForwardRuntimeModelArtifact(QByteArrayView modelJson,
                                         QByteArrayView sha256,
                                         QJsonObject *validatedModel = nullptr);

QString projectRevisionStatusName(ProjectRevisionStatus status);
bool parseProjectRevisionStatus(QStringView text, ProjectRevisionStatus *status);
bool validateProjectRevision(const ProjectRevision &revision,
                             QString *error = nullptr);

}  // namespace powercommscada::project
