#include "powercommscada/app/DeploymentBusinessGrant.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>

namespace powercommscada::app {
namespace {
bool identifier(QStringView value) {
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._:-]{0,63}\\z"));
    return pattern.matchView(value).hasMatch();
}
bool timestamp(const QJsonValue &value, QDateTime *out) {
    if (!value.isString()) return false;
    *out = QDateTime::fromString(value.toString(), Qt::ISODateWithMs);
    return out->isValid() && out->timeSpec() == Qt::UTC
        && out->toString(Qt::ISODateWithMs) == value.toString();
}
bool version(const QJsonValue &value, quint64 *out) {
    if (!value.isString()) return false;
    bool ok = false;
    *out = value.toString().toULongLong(&ok);
    return ok && *out > 0 && QString::number(*out) == value.toString();
}
}

std::optional<QString> authorizeDeploymentBusinessGrant(
    QByteArrayView bytes, QStringView expectedInstanceId,
    const identity::CurrentSessionResult &current, const QDateTime &now, bool localInstance)
{
    if (!identifier(expectedInstanceId)
        || !now.isValid() || now.timeSpec() != Qt::UTC || !current.succeeded()
        || !current.evaluatedAtUtc.isValid() || current.evaluatedAtUtc.timeSpec() != Qt::UTC
        || current.evaluatedAtUtc.msecsTo(now) < 0 || current.evaluatedAtUtc.msecsTo(now) > 2000)
        return std::nullopt;
    const auto &session = *current.success;
    if (!session.user.enabled || session.authorization.authzVersion != session.user.authzVersion
        || identity::SessionTokenService{}.evaluate(session.session, session.user, now) != identity::SessionState::Active)
        return std::nullopt;
    // The built-in administrator already owns deployment.manage through IAM.
    // Reuse that live binding rather than requiring a second expiring bootstrap grant.
    // Never authorize by the editable login name alone.
    if (session.user.userId == u"builtin-admin") {
        for (const auto &binding : session.authorization.bindings) {
            if (binding.roleId != u"builtin-administrator"
                || binding.projectId != u"default-project"
                || binding.scopeType != identity::ScopeType::Project
                || binding.scopeId != u"default-project") continue;
            if (identity::AuthorizationEvaluator{}.allowsInAnyScope(session.user.userId,
                    {binding}, u"deployment.manage", now))
                return QStringLiteral("iam-builtin-administrator");
        }
    }
    if(localInstance&&session.user.userId==u"local-admin"){
        for(const auto &binding:session.authorization.bindings)
            if(binding.roleId==u"local-admin"&&binding.projectId==u"local-project"&&binding.scopeType==identity::ScopeType::Project&&binding.scopeId==u"local-project"
                &&identity::AuthorizationEvaluator{}.allowsInAnyScope(session.user.userId,{binding},u"deployment.manage",now))return QStringLiteral("iam-local-administrator");
    }
    if (bytes.isEmpty() || bytes.size() > 256 * 1024) return std::nullopt;
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(bytes.toByteArray(), &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) return std::nullopt;
    const auto root = document.object();
    if (root.size() != 3 || root.value("schemaVersion") != QJsonValue(1)
        || root.value("instanceId").toString() != expectedInstanceId
        || !root.value("grants").isArray() || root.value("grants").toArray().size() > 128)
        return std::nullopt;
    QSet<QString> ids;
    std::optional<QString> matching;
    for (const auto &value : root.value("grants").toArray()) {
        if (!value.isObject()) return std::nullopt;
        const auto g = value.toObject();
        const auto grantId = g.value("grantId").toString();
        const auto subjectId = g.value("subjectId").toString();
        QDateTime from, until;
        quint64 authzVersion = 0;
        if (g.size() != 8 || !identifier(grantId) || ids.contains(grantId)
            || !identifier(subjectId) || g.value("instanceId").toString() != expectedInstanceId
            || g.value("permission") != QJsonValue("deployment.manage") || !g.value("enabled").isBool()
            || !version(g.value("authzVersion"), &authzVersion)
            || !timestamp(g.value("validFrom"), &from) || !timestamp(g.value("validUntil"), &until)
            || from >= until) return std::nullopt;
        ids.insert(grantId);
        if (g.value("enabled").toBool() && subjectId == session.user.userId
            && authzVersion == session.user.authzVersion && from <= now && now < until)
            matching = grantId;
    }
    return matching;
}

} // namespace powercommscada::app
