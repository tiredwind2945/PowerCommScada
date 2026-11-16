#pragma once

#include "powercommscada/identity/AuthorizationModels.h"
#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <algorithm>
#include <optional>

namespace powercommscada::persistence::mysql::scope_expansion {
struct Grant {
    identity::ScopeType type;
    QString id, permission, subjectType, subjectId, bindingId;
};

// The grant's scope key is its only match criterion. Comparing the sets of
// matching keys avoids a point-by-grant Cartesian product while retaining each
// grant's SQL order and independently recording every newly accessible edge.
class Comparator {
public:
    explicit Comparator(const QVector<Grant> &grants) : m_grants(grants) {
        for (qsizetype i = 0; i < grants.size(); ++i)
            m_byScope[key(grants[i].type, grants[i].id)].append(int(i));
    }
    bool compare(identity::ScopeType type, QStringView id, bool metadata,
                 const std::optional<identity::ResourceContext> &before,
                 const std::optional<identity::ResourceContext> &after,
                 QSet<QString> *permissions, QJsonArray *relations) {
        auto added = keys(after);
        added.subtract(keys(before));
        QVector<int> matching;
        for (const auto &scope : added) {
            const auto it = m_byScope.constFind(scope);
            if (it == m_byScope.cend()) continue;
            for (const int index : it.value()) {
                if (metadata && m_grants[index].permission != u"equipment.read") continue;
                // The persistent plan accepts at most 10000 relationship entries.
                if (m_count + matching.size() >= 10000) return false;
                matching.append(index);
            }
        }
        std::sort(matching.begin(), matching.end());
        for (const int index : matching) {
            const auto &grant = m_grants[index];
            permissions->insert(grant.permission);
            if (relations) relations->append(QJsonObject{{"subjectType",grant.subjectType},
                {"subjectId",grant.subjectId},{"bindingId",grant.bindingId},
                {"permission",grant.permission},{"resourceType",identity::scopeTypeName(type)},
                {"resourceId",id.toString()}});
        }
        m_count += matching.size();
        return true;
    }
private:
    static QString key(identity::ScopeType type, const QString &id) {
        return QString::number(int(type)) + QChar(0x1f) + id;
    }
    static QSet<QString> keys(const std::optional<identity::ResourceContext> &context) {
        QSet<QString> result;
        if (!context) return result;
        for (auto it = context->scopeIds.cbegin(); it != context->scopeIds.cend(); ++it)
            result.insert(key(it.key(), it.value()));
        for (auto it = context->trustedAncestorIds.cbegin(); it != context->trustedAncestorIds.cend(); ++it)
            for (const auto &id : it.value()) result.insert(key(it.key(), id));
        return result;
    }
    const QVector<Grant> &m_grants;
    QMap<QString, QVector<int>> m_byScope;
    qsizetype m_count = 0;
};
}
