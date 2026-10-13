#include "powercommscada/identity/UserLookupService.h"

#include <QRegularExpression>

#include <algorithm>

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

bool canReadUserDirectory(const CurrentSessionSuccess &session,
                         const ResourceContext &resource,
                         const QDateTime &nowUtc)
{
    AuthorizationEvaluator evaluator;
    if (!evaluator.allows(session.user.userId,session.authorization.bindings,
                          u"iam.user.read",resource,nowUtc))
        return false;
    // This legacy directory is shared by all workspaces, but an API deep link must
    // still require an entry grant in the same requested project.
    for (const auto permission : {u"workspace.ops.enter",u"workspace.engineering.enter",
                                 u"workspace.diagnostics.enter"}) {
        if (evaluator.allows(session.user.userId,session.authorization.bindings,
                             permission,resource,nowUtc))
            return true;
    }
    return false;
}

}  // namespace

UserLookupService::UserLookupService(IIdentityRepository &identities,
                                     IAuthorizationRepository &authorizations,
                                     SessionService &sessions)
    : m_identities(identities)
    , m_authorizations(authorizations)
    , m_sessions(sessions)
{
}

UserLookupResult UserLookupService::lookup(UserLookupRequest request)
{
    struct TokenWipe final {
        QString &token;
        ~TokenWipe() { wipe(token); }
    } tokenWipe{request.rawToken};
    if (!stableId(request.projectId) || !stableId(request.userId)
        || !request.nowUtc.isValid() || request.nowUtc.timeSpec() != Qt::UTC) {
        return {UserLookupOutcome::InvalidRequest, std::nullopt};
    }

    CurrentSessionResult current = m_sessions.currentSession(
        CurrentSessionRequest{request.rawToken, request.nowUtc, true});
    if (current.outcome == CurrentSessionOutcome::InvalidSession)
        return {UserLookupOutcome::InvalidSession, std::nullopt};
    if (!current.succeeded())
        return {UserLookupOutcome::ServiceUnavailable, std::nullopt};

    ResourceContext resource;
    resource.projectId = request.projectId;
    if (!canReadUserDirectory(*current.success,resource,request.nowUtc)) {
        return {UserLookupOutcome::Forbidden, std::nullopt};
    }

    auto target = m_identities.findById(request.userId);
    if (!target) return {UserLookupOutcome::ServiceUnavailable, std::nullopt};
    if (!target.value()) return {UserLookupOutcome::NotFound, std::nullopt};

    auto targetAuthorization = m_authorizations.loadForHumanUser(request.userId);
    if (!targetAuthorization)
        return {UserLookupOutcome::ServiceUnavailable, std::nullopt};
    const auto &bindings = targetAuthorization.value().bindings;
    const bool belongsToProject = std::any_of(
        bindings.cbegin(), bindings.cend(), [&](const RoleBinding &binding) {
            return binding.subjectId == request.userId && binding.enabled
                && binding.projectId == request.projectId
                && (!binding.validFrom.isValid()
                    || request.nowUtc >= binding.validFrom)
                && (!binding.validUntil.isValid()
                    || request.nowUtc < binding.validUntil);
        });
    if (!belongsToProject)
        return {UserLookupOutcome::NotFound, std::nullopt};
    return {UserLookupOutcome::Success, target.value()->user};
}

UserDirectoryResult UserLookupService::list(UserDirectoryRequest request)
{
    struct TokenWipe final {
        QString &token;
        ~TokenWipe() { wipe(token); }
    } tokenWipe{request.rawToken};
    if (!stableId(request.projectId)
        || (!request.afterUserId.isEmpty() && !stableId(request.afterUserId))
        || request.limit < 1 || request.limit > 100
        || !request.nowUtc.isValid() || request.nowUtc.timeSpec() != Qt::UTC) {
        return {UserLookupOutcome::InvalidRequest, {}, {}};
    }

    CurrentSessionResult current = m_sessions.currentSession(
        CurrentSessionRequest{request.rawToken, request.nowUtc, true});
    if (current.outcome == CurrentSessionOutcome::InvalidSession)
        return {UserLookupOutcome::InvalidSession, {}, {}};
    if (!current.succeeded())
        return {UserLookupOutcome::ServiceUnavailable, {}, {}};
    ResourceContext resource;
    resource.projectId = request.projectId;
    if (!canReadUserDirectory(*current.success,resource,request.nowUtc)) {
        return {UserLookupOutcome::Forbidden, {}, {}};
    }

    auto page = m_authorizations.listUsersForProject(
        request.projectId, request.afterUserId, request.limit + 1,
        request.nowUtc);
    if (!page)
        return {UserLookupOutcome::ServiceUnavailable, {}, {}};
    QVector<UserAccount> users = page.takeValue();
    QString nextAfterUserId;
    if (users.size() > request.limit) {
        users.resize(request.limit);
        nextAfterUserId = users.constLast().userId;
    }
    return {UserLookupOutcome::Success, std::move(users), nextAfterUserId};
}

}  // namespace powercommscada::identity
