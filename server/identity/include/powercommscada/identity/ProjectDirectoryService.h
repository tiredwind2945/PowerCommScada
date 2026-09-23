#pragma once

#include "powercommscada/identity/SessionService.h"

namespace powercommscada::identity {

struct ProjectDirectoryRequest
{
    QString rawToken;
    QString afterProjectId;
    int limit = 20;
    QDateTime nowUtc;
};

enum class ProjectDirectoryOutcome
{
    Success,
    InvalidRequest,
    InvalidSession,
    Forbidden,
    ServiceUnavailable,
};

struct ProjectDirectoryResult
{
    ProjectDirectoryOutcome outcome = ProjectDirectoryOutcome::ServiceUnavailable;
    QVector<AuthorizedProjectSummary> projects;
    QString nextAfterProjectId;
};

class ProjectDirectoryService final
{
public:
    ProjectDirectoryService(IAuthorizationRepository &authorizations,
                            SessionService &sessions);
    ProjectDirectoryResult list(ProjectDirectoryRequest request);

private:
    IAuthorizationRepository &m_authorizations;
    SessionService &m_sessions;
    AuthorizationEvaluator m_evaluator;
};

}  // namespace powercommscada::identity
