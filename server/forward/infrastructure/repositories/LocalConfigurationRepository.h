#pragma once

#include "../configauthority.h"
#include "../storagepolicy.h"
#include <QByteArray>
#include <QVector>
#include <memory>
#include <optional>

namespace PowerCommForwarder {

// All methods are synchronous and stay on the owning application worker. SQL
// connections and cursors remain private; a mutation owns its full transaction.
class LocalConfigurationRepository final {
public:
    struct Mutation {
        QString error;
        QString revision;
        bool auditFailed = false;
        bool ok() const { return error.isEmpty(); }
    };
    template<typename T> struct Read {
        bool ok = true;
        std::optional<T> value;
    };
    struct Revision { QString id, sha256, status, createdAt; };
    struct Operation { QString state, error; };
    struct ImportRecord { QString id, revision, createdAt; QJsonObject provenance; };
    struct AuditRecord { QString id, time, action, resource, result, traceId; };
    struct LogRecord { QString id, time, level, resource, message; };
    template<typename T> struct Page { QVector<T> items; int total = 0; };
    struct LogFilter { std::optional<QString> level, resource, from, to; QString text, sort = "id", order = "desc"; };

    explicit LocalConfigurationRepository(QString directory);
    ~LocalConfigurationRepository();
    LocalConfigurationRepository(const LocalConfigurationRepository &) = delete;
    LocalConfigurationRepository &operator=(const LocalConfigurationRepository &) = delete;
    bool initialize(const ConfigAuthority &authority, const QByteArray &emptyProject, QString *error);
    QString metadata(const QString &key) const;
    QByteArray project(const QString &revision) const;
    Read<Revision> revision(const QString &id) const;
    Read<Operation> operation(const QString &id) const;
    Read<Page<Revision>> revisions(int offset, int limit) const;
    Read<Page<ImportRecord>> imports(int offset, int limit) const;
    Read<Page<AuditRecord>> audits(int offset, int limit) const;
    Read<Page<LogRecord>> logs(const LogFilter &filter, int offset, int limit) const;
    bool protectedRevisions(const QStringList &scopes, QStringList *ids, QString *error) const;

    Mutation saveDraft(const QByteArray &project, const QString &trace, const QString &restoredFrom = {});
    Mutation saveImportedDraft(const QByteArray &project, const QString &jobId, const QJsonObject &provenance, const QString &trace);
    Mutation validateRevision(const QString &revision, const QString &trace);
    Mutation beginApply(const QString &operationId, const QString &revision, const QString &trace, bool rollback);
    Mutation completeApply(const QString &operationId, const QString &revision, const QString &trace);
    bool failOperation(const QString &operationId, const QString &message);
    bool appendAudit(const QString &action, const QString &resource, const QString &result, const QString &trace);
    bool appendLog(const QString &level, const QString &resource, const QString &message);

    StoragePolicy::Result storageStatus(const QStringList &queues, const QStringList &protectedIds, const QDateTime &at) const;
    StoragePolicy::Result updateStoragePolicy(const QJsonObject &policy, const QString &expectedDraft,
        const QString &expectedPolicy, const QString &trace, const QStringList &queues,
        const QStringList &protectedIds, const QDateTime &at);
    StoragePolicy::Result maintainStorage(const QString &expectedDraft, const QString &expectedPolicy,
        const QString &trace, const QStringList &queues, const QStringList &protectedIds,
        const QDateTime &at, bool automatic = false);
    StoragePolicy::Result automaticStorageConfiguration() const;
private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace PowerCommForwarder
