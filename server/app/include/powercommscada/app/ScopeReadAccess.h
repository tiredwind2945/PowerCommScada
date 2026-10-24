#pragma once

#include "powercommscada/identity/ScopeGraph.h"
#include "powercommscada/identity/SessionService.h"
#include "powercommscada/transport/HttpTypes.h"
#include <QStringList>
#include <memory>

namespace powercommscada::app {

// Per-host injected ports. The resolver reads only a trusted current security
// graph; historical payloads and browser-supplied directory fields never supply
// ancestors. An absent port preserves exact authorization in older unit fixtures.
struct ScopeReadAccess {
    using GuardFactory = std::function<transport::OutboundGuard(
        const identity::CurrentSessionResult &, const QVector<identity::ScopeGraphStamp> &)>;
    std::shared_ptr<const identity::IResourceScopeResolver> resolver;
    GuardFactory guardFactory;
    // Active IDs from the verified current published directory. Historical
    // owner paths retained in the graph must not populate runtime navigation.
    std::function<QStringList(QStringView)> equipmentIds;

    std::optional<identity::ResourceContext> point(QStringView project, QStringView id) const {
        if (resolver) return resolver->resolve(project, identity::ScopeType::Point, id);
        identity::ResourceContext result;
        result.projectId = project.toString();
        result.scopeIds.insert(identity::ScopeType::Point, id.toString());
        return result;
    }
    bool allows(QStringView subject, const QVector<identity::RoleBinding> &bindings,
                QStringView permission, QStringView project, QStringView pointId,
                const QDateTime &now, bool inherit = true) const {
        const auto resource = point(project, pointId);
        if (!resource) return false;
        const identity::AuthorizationEvaluator evaluator;
        return inherit ? evaluator.allowsRead(subject, bindings, permission, *resource, now)
                       : evaluator.allows(subject, bindings, permission, *resource, now);
    }
    bool capture(QStringView project, QVector<identity::ScopeGraphStamp> &stamps) const {
        if (!resolver) return true;
        for (const auto &old : stamps) if (old.projectId == project) return resolver->stillCurrent(old);
        const auto stamp = resolver->currentStamp(project);
        if (!stamp) return false;
        stamps.append(*stamp);
        return true;
    }
    bool current(const QVector<identity::ScopeGraphStamp> &stamps) const {
        if (!resolver) return true;
        for (const auto &stamp : stamps) if (!resolver->stillCurrent(stamp)) return false;
        return true;
    }
    bool protect(transport::HttpResponse &response, const identity::CurrentSessionResult &session,
                 const QVector<identity::ScopeGraphStamp> &stamps) const {
        if (!current(stamps)) return false;
        if (!guardFactory) return !resolver; // production injection is fail closed
        auto guard = guardFactory(session, stamps);
        if (!guard || !session.succeeded()) return false;
        // Time-limited grants can expire without a database mutation. Until a
        // narrower used-grant proof is supplied, conservatively fence at the
        // earliest expiry of any grant active in this authorization snapshot.
        QDateTime expires;
        for (const auto &binding : session.success->authorization.bindings) {
            if (!binding.enabled || binding.subjectId != session.success->user.userId
                || binding.roleId.isEmpty() || !binding.validUntil.isValid()
                || (binding.validFrom.isValid() && session.evaluatedAtUtc < binding.validFrom)
                || session.evaluatedAtUtc >= binding.validUntil) continue;
            if (!expires.isValid() || binding.validUntil < expires) expires = binding.validUntil;
        }
        response.outboundGuard = [guard = std::move(guard), expires](const std::function<void()> &enqueue) {
            bool sent = false;
            const bool current = guard([&] {
                if (expires.isValid() && QDateTime::currentDateTimeUtc() >= expires) return;
                enqueue(); sent = true;
            });
            return current && sent;
        };
        return true;
    }
};

} // namespace powercommscada::app
