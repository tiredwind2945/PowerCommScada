#pragma once
#include "powercommscada/equipment/EquipmentDirectory.h"
#include "powercommscada/identity/ScopeGraph.h"
#include "powercommscada/persistence/DbContracts.h"
#include <QDateTime>
#include <QJsonObject>
#include <QJsonArray>
#include <functional>
#include <optional>

namespace powercommscada::equipment {
inline constexpr qsizetype MaximumPointAssignments = 10000;
inline constexpr qsizetype MaximumPublishedScopePoints = 200000;
inline constexpr qsizetype MaximumSecurityGraphBytes = identity::MaximumScopeGraphBytes;
inline constexpr int ScopePlanLifetimeSeconds = 300;
struct PointAssignment { QString pointId; QString ownerType; QString ownerId; quint64 rowVersion = 0; };
struct PointAssignmentChange { QString pointId; QString ownerType; QString ownerId; quint64 expectedRowVersion = 0; };
struct PointAssignmentRecord {
    QString projectId, revisionId;
    quint64 rowVersion = 0;
    QVector<PointAssignment> assignments;
};
struct ScopeVersionStamp {
    quint64 revisionRowVersion = 0, directoryRowVersion = 0, assignmentRowVersion = 0;
    quint64 iamVersion = 0, graphVersion = 0;
};
struct SecurityGraphRecord {
    QString projectId, revisionId;
    quint64 graphVersion = 0, directoryRowVersion = 0, assignmentRowVersion = 0, iamVersion = 0;
    QByteArray graphJson, sha256;
    QString pendingPublicationId;
};
struct EquipmentScopePlan {
    QString projectId, revisionId, planId, actorUserId, state;
    ScopeVersionStamp versions;
    quint64 rowVersion = 1;
    QByteArray graphJson, graphSha256, sourceSha256;
    bool expansionRequired = false;
    QStringList expandedPermissions;
    QJsonArray expansions;
    QString confirmedBy, confirmedSessionId;
    quint64 confirmedAuthzVersion = 0;
    QDateTime createdAtUtc, expiresAtUtc;
};
struct ScopeSecurityHead {
    QString projectId, revisionId, pendingPublicationId;
    quint64 graphVersion = 0, iamVersion = 1;
    QByteArray contentSha256;
    bool awaitingActivation = false;
};
struct EquipmentScopeOperation {
    QString projectId, revisionId, operationId, actorUserId, kind, planId;
    quint64 assignmentRowVersion = 0, revisionRowVersion = 0, graphVersion = 0;
    QByteArray requestSha256, contentSha256;
    QDateTime createdAtUtc;
    bool replayed = false;
};
/// A current same-binding authorization, evaluated inside the transaction.
/// The callback is trusted composition, never a client supplied approval flag.
struct ScopeAuthorization {
    QString actorUserId, sessionId;
    quint64 authzVersion = 0;
    bool structureAllowed = false;
    bool expansionAllowed = false;
    QStringList delegablePermissions;
    bool publicationAllowed = false;
};
using ScopeAuthorizer = std::function<ScopeAuthorization()>;
QByteArray encodePointAssignments(const PointAssignmentRecord &);
bool decodePointAssignments(QByteArrayView, PointAssignmentRecord *, QString *error = nullptr);
bool validatePointAssignments(const PointAssignmentRecord &, const EquipmentDirectory &, const QSet<QString> &pointIds, QString *error = nullptr);
bool validateSecurityGraph(const SecurityGraphRecord &, QString *error = nullptr);
bool buildSecurityGraph(const EquipmentDirectory &, const PointAssignmentRecord &, const QSet<QString> &pointIds,
    const std::optional<SecurityGraphRecord> &previous, const ScopeVersionStamp &, SecurityGraphRecord *, QString *error = nullptr);
QJsonObject scopePlanToJson(const EquipmentScopePlan &);
bool scopePlanFromJson(const QJsonObject &, EquipmentScopePlan *, QString *error = nullptr);
QJsonObject scopeOperationToJson(const EquipmentScopeOperation &);
bool scopeOperationFromJson(const QJsonObject &, EquipmentScopeOperation *, QString *error = nullptr);
}
