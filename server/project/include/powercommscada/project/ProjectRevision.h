#pragma once

#include <QDateTime>
#include <QString>
#include <QStringView>

namespace powercommscada::project {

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
    QDateTime createdAtUtc;
    QDateTime updatedAtUtc;

    bool operator==(const ProjectRevision &other) const;
};

QString projectRevisionStatusName(ProjectRevisionStatus status);
bool parseProjectRevisionStatus(QStringView text, ProjectRevisionStatus *status);
bool validateProjectRevision(const ProjectRevision &revision,
                             QString *error = nullptr);

}  // namespace powercommscada::project
