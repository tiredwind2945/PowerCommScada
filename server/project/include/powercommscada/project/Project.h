#pragma once

#include <QDateTime>
#include <QString>

namespace powercommscada::project {

enum class ProjectStatus
{
    PendingActivation,
    Active,
    Disabled,
};

struct Project
{
    QString projectId;
    QString name;
    ProjectStatus status = ProjectStatus::PendingActivation;
    QString activeRevisionId;
    quint64 rowVersion = 1;
    QDateTime createdAtUtc;
    QDateTime updatedAtUtc;

    bool operator==(const Project &other) const
    {
        return projectId == other.projectId && name == other.name
            && status == other.status && activeRevisionId == other.activeRevisionId
            && rowVersion == other.rowVersion && createdAtUtc == other.createdAtUtc
            && updatedAtUtc == other.updatedAtUtc;
    }
};

QString projectStatusName(ProjectStatus status);
bool parseProjectStatus(QStringView value, ProjectStatus *status);
bool validateProject(const Project &project, QString *error = nullptr);

}  // namespace powercommscada::project
