#pragma once
#include "powercommscada/identity/audit/AuditContext.h"
#include <QByteArray>
#include <QDateTime>
#include <QJsonObject>
#include <functional>

namespace powercommscada::identity::audit {
struct AuditEvent {
    QString projectId;
    QString actorId;
    QString action;
    QString subjectType;
    QString subjectId;
    QString outcome;
    QDateTime occurredAtUtc;
    QJsonObject details;
    QString moduleId = QStringLiteral("identity");
    AuditContext context;
};
struct PreparedAuditEvent {
    QString stableId;
    AuditEvent event;
    QByteArray payloadSha256;
};
using AuditEventRecorder = std::function<bool(AuditEvent)>;
struct StoredAuditEvent {
    quint64 sequence = 0;
    PreparedAuditEvent record;
    /// Older records lack a stored digest; archive verification must report this gap.
    bool legacyUnverified = false;
};
bool validateAuditEvent(const AuditEvent &event, QString *error = nullptr);
QJsonObject encodeAuditContext(const AuditContext &context);
bool decodeAuditContext(const QJsonObject &object, AuditContext *context, QString *error = nullptr);
} // namespace powercommscada::identity::audit
