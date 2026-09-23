#include "powercommscada/identity/ProjectDirectoryService.h"

#include <QRegularExpression>

namespace powercommscada::identity {
namespace {

bool stableId(QStringView value)
{
    static const QRegularExpression pattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    return pattern.match(value).hasMatch();
}

void wipe(QString &value)
{
    value.detach();
    for (QChar &character : value) character = QChar{};
    value.clear();
}

}  // namespace

ProjectDirectoryService::ProjectDirectoryService(
    IAuthorizationRepository &authorizations, SessionService &sessions)
    : m_authorizations(authorizations), m_sessions(sessions)
{
}

ProjectDirectoryResult ProjectDirectoryService::list(ProjectDirectoryRequest request)
{
    struct TokenWipe final {
        QString &token;
        ~TokenWipe() { wipe(token); }
    } tokenWipe{request.rawToken};
    if ((!request.afterProjectId.isEmpty() && !stableId(request.afterProjectId))
        || request.limit < 1 || request.limit > 100
        || !request.nowUtc.isValid() || request.nowUtc.timeSpec() != Qt::UTC) {
        return {ProjectDirectoryOutcome::InvalidRequest, {}, {}};
    }

    CurrentSessionResult current = m_sessions.currentSession(
        CurrentSessionRequest{request.rawToken, request.nowUtc, true});
    if (current.outcome == CurrentSessionOutcome::InvalidSession)
        return {ProjectDirectoryOutcome::InvalidSession, {}, {}};
    if (!current.succeeded())
        return {ProjectDirectoryOutcome::ServiceUnavailable, {}, {}};

    const QString userId = current.success->user.userId;
    const auto &bindings = current.success->authorization.bindings;
    bool hasProjectRead = false;
    for (const RoleBinding &binding : bindings) {
        ResourceContext resource;
        resource.projectId = binding.projectId;
        if (m_evaluator.allows(userId, {binding}, u"project.read",
                               resource, request.nowUtc)) {
            hasProjectRead = true;
            break;
        }
    }
    if (!hasProjectRead)
        return {ProjectDirectoryOutcome::Forbidden, {}, {}};

    auto page = m_authorizations.listProjectsForUser(
        userId, request.afterProjectId, request.limit + 1, request.nowUtc);
    if (!page)
        return {ProjectDirectoryOutcome::ServiceUnavailable, {}, {}};
    QVector<AuthorizedProjectSummary> projects = page.takeValue();
    for (const auto &entry : projects) {
        ResourceContext resource;
        resource.projectId = entry.projectId;
        if (!m_evaluator.allows(userId, bindings, u"project.read",
                                resource, request.nowUtc)) {
            return {ProjectDirectoryOutcome::ServiceUnavailable, {}, {}};
        }
    }
    QString nextAfterProjectId;
    if (projects.size() > request.limit) {
        projects.resize(request.limit);
        nextAfterProjectId = projects.constLast().projectId;
    }
    return {ProjectDirectoryOutcome::Success, std::move(projects),
            nextAfterProjectId};
}

}  // namespace powercommscada::identity
