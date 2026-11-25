#pragma once

#include <QString>
#include <QByteArray>
#include <functional>
#include <optional>

namespace powercommscada::app {

// Internal storage only. No authorization is implied by possession of this object.
// The directory and its state/lock files must be provisioned privately in advance.
class DeploymentBusinessStore {
public:
    enum class Status { Ok, Unavailable, Invalid, Conflict, DuplicateMismatch, Denied, Full, Unknown, NotFound };
    struct Operation {
        QString operationId, business, actorId, grantId, sessionId, requestId, authzVersion, timeUtc;
        quint64 expectedVersion = 0, resultVersion = 0;
        QString status, code; // SQLite supervisor outcome; legacy records leave these empty.
    };
    struct Result {
        Status status = Status::Unavailable;
        QString business;
        quint64 version = 0;
        std::optional<Operation> operation;
    };
    DeploymentBusinessStore(QString directory, QString instanceId);
    Result read() const;
    QByteArray grants() const;
    // Internal only; caller must independently authorize read/lookup. An operation
    // ID is not an authorization token.
    Result lookup(const QString &operationId) const;
    // authorize must recheck the current human session, one instance grant and
    // instance lease for the same actor and same grant. All audit fields and time
    // must be derived by the server, never supplied as trusted client input.
    // It is called under the cross-process lock before staging
    // immediately before rename and after commit; it must not cache authorization.
    // Session, grant and lease changes must share a commit/revocation barrier
    // with this lock, otherwise callbacks alone cannot close their races.
    // A failed post-commit check returns Unknown: query the original operation
    // under current authorization rather than submitting a new operation.
    Result write(Operation request, const std::function<bool()> &authorize) const;
private:
    QString m_directory;
    QString m_instanceId;
};
}
