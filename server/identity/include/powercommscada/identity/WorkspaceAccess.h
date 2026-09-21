#pragma once

#include "powercommscada/identity/Authorization.h"

#include <QString>
#include <QVector>

namespace powercommscada::identity {

struct WorkspaceDefinition
{
    QString id;
    QString displayName;
    QString entryPermission;
    QString entryPath;
    QString icon;
    int displayOrder = 0;
    bool enabled = true;
};

enum class WorkspaceEntryDecision
{
    NoAccess,
    EnterSingle,
    Choose,
};

struct WorkspaceAccessResult
{
    WorkspaceEntryDecision decision = WorkspaceEntryDecision::NoAccess;
    QVector<WorkspaceDefinition> availableWorkspaces;
};

class WorkspaceAccess
{
public:
    WorkspaceAccessResult evaluate(QStringView subjectId,
                                   const QVector<RoleBinding> &bindings,
                                   const QVector<WorkspaceDefinition> &registeredWorkspaces,
                                   const QDateTime &nowUtc) const;

private:
    AuthorizationEvaluator m_authorization;
};

}  // namespace powercommscada::identity
