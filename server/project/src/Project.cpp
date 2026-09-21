#include "powercommscada/project/Project.h"

#include <QRegularExpression>

namespace powercommscada::project {

QString projectStatusName(ProjectStatus status)
{
    switch (status) {
    case ProjectStatus::PendingActivation:
        return QStringLiteral("pending_activation");
    case ProjectStatus::Active:
        return QStringLiteral("active");
    case ProjectStatus::Disabled:
        return QStringLiteral("disabled");
    }
    return {};
}

bool parseProjectStatus(QStringView value, ProjectStatus *status)
{
    if (!status)
        return false;
    if (value == QStringLiteral("pending_activation")) {
        *status = ProjectStatus::PendingActivation;
        return true;
    }
    if (value == QStringLiteral("active")) {
        *status = ProjectStatus::Active;
        return true;
    }
    if (value == QStringLiteral("disabled")) {
        *status = ProjectStatus::Disabled;
        return true;
    }
    return false;
}

bool validateProject(const Project &project, QString *error)
{
    static const QRegularExpression idPattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    if (!idPattern.match(project.projectId).hasMatch()) {
        if (error)
            *error = QStringLiteral("projectId 必须是 1～64 位稳定 ASCII 标识");
        return false;
    }
    const QString trimmedName = project.name.trimmed();
    if (trimmedName.isEmpty() || trimmedName.size() > 200) {
        if (error)
            *error = QStringLiteral("工程名称必须是 1～200 个非空字符");
        return false;
    }
    if (!project.activeRevisionId.isEmpty()
        && !idPattern.match(project.activeRevisionId).hasMatch()) {
        if (error)
            *error = QStringLiteral("activeRevisionId 不是有效稳定标识");
        return false;
    }
    if (project.status == ProjectStatus::Active && project.activeRevisionId.isEmpty()) {
        if (error)
            *error = QStringLiteral("活动工程必须引用活动修订");
        return false;
    }
    if (project.rowVersion == 0) {
        if (error)
            *error = QStringLiteral("rowVersion 必须大于零");
        return false;
    }
    return true;
}

}  // namespace powercommscada::project
