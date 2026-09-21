#include "powercommscada/identity/WorkspaceAccess.h"

#include <algorithm>

namespace powercommscada::identity {

WorkspaceAccessResult WorkspaceAccess::evaluate(
    QStringView subjectId, const QVector<RoleBinding> &bindings,
    const QVector<WorkspaceDefinition> &registeredWorkspaces,
    const QDateTime &nowUtc) const
{
    WorkspaceAccessResult result;
    QSet<QString> seenWorkspaceIds;

    for (const WorkspaceDefinition &workspace : registeredWorkspaces) {
        if (!workspace.enabled || workspace.id.isEmpty() || workspace.entryPath.isEmpty()
            || seenWorkspaceIds.contains(workspace.id)
            || !m_authorization.allowsInAnyScope(subjectId, bindings,
                                                 workspace.entryPermission, nowUtc)) {
            continue;
        }

        seenWorkspaceIds.insert(workspace.id);
        result.availableWorkspaces.push_back(workspace);
    }

    std::sort(result.availableWorkspaces.begin(), result.availableWorkspaces.end(),
              [](const WorkspaceDefinition &left, const WorkspaceDefinition &right) {
                  if (left.displayOrder != right.displayOrder)
                      return left.displayOrder < right.displayOrder;
                  return left.id < right.id;
              });

    if (result.availableWorkspaces.size() == 1)
        result.decision = WorkspaceEntryDecision::EnterSingle;
    else if (result.availableWorkspaces.size() > 1)
        result.decision = WorkspaceEntryDecision::Choose;

    return result;
}

}  // namespace powercommscada::identity
