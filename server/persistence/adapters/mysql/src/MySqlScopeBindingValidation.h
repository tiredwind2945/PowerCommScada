#pragma once
#include "powercommscada/persistence/mysql/MySqlEquipmentScopeRepository.h"
#include "powercommscada/identity/ScopeGraph.h"
#include "powercommscada/identity/AuthorizationModels.h"
#include <QCryptographicHash>
#include <QSqlQuery>
#include <QVariant>

namespace powercommscada::persistence::mysql {
/// Caller owns the transaction and project lock. Exact bindings in pre-graph
/// installations keep their legacy behavior; inherited grants never do.
inline DbResult<void> validateScopeBindingTargetInTransaction(QSqlDatabase &database,
    const identity::SubjectRoleScopeBinding &binding, bool rejectPending)
{
    const auto denied = [](const char *code) { return DbResult<void>::failure({
        DbErrorCode::Conflict, QStringLiteral("当前可信范围不可用于该授权"),QString::fromLatin1(code),false}); };
    auto locked = MySqlEquipmentScopeRepository::lockHeadInTransaction(database,binding.projectId);
    if (!locked) return DbResult<void>::failure(locked.error());
    const auto &head = locked.value();
    if (binding.scopeType == identity::ScopeType::Project) return DbResult<void>::success();
    if (rejectPending && !head.pendingPublicationId.isEmpty()) return denied("IAM_SCOPE_INSTALLATION_PENDING");
    if (!head.graphVersion) return binding.scopeMatchPolicy == identity::ScopeMatchPolicy::ExactV1
        ? DbResult<void>::success() : denied("IAM_TRUSTED_SCOPE_REQUIRED");
    QSqlQuery graph(database);
    graph.prepare(QStringLiteral("SELECT revision_id,content_sha256,graph_json FROM project_scope_graphs WHERE project_id=? AND graph_version=?"));
    graph.addBindValue(binding.projectId); graph.addBindValue(QVariant::fromValue(head.graphVersion));
    if (!graph.exec() || !graph.next()) return denied("IAM_TRUSTED_SCOPE_UNAVAILABLE");
    const auto bytes = graph.value(2).toByteArray(); identity::ScopeGraph decoded;
    if (head.contentSha256.size() != 32 || graph.value(0).toString() != head.revisionId
        || graph.value(1).toByteArray() != head.contentSha256.toHex()
        || QCryptographicHash::hash(bytes,QCryptographicHash::Sha256) != head.contentSha256
        || !identity::decodeScopeGraph(bytes,&decoded) || decoded.projectId != binding.projectId
        || decoded.revisionId != head.revisionId || decoded.graphVersion != head.graphVersion
        || !identity::scopeGraphContains(decoded,binding.scopeType,binding.scopeId,
            binding.scopeType == identity::ScopeType::Point && binding.scopeMatchPolicy == identity::ScopeMatchPolicy::ExactV1))
        return denied("IAM_SCOPE_OBJECT_NOT_FOUND");
    return DbResult<void>::success();
}
}
