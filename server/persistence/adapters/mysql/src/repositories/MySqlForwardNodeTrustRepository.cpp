#include "powercommscada/persistence/mysql/MySqlForwardNodeTrustRepository.h"
#include "powercommscada/persistence/mysql/MySqlAuditAppend.h"
#include "powercommscada/persistence/ThreadBoundResource.h"
#include "../infrastructure/MySqlDriverRegistration.h"
#include <QRegularExpression>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>
#include <limits>

namespace powercommscada::persistence::mysql {
namespace {
DbError fail(DbErrorCode c, const char *diagnostic) {
    return {c, QStringLiteral("节点机器身份仓储操作失败"), QString::fromLatin1(diagnostic), false};
}
DbError sqlFail(const QSqlError &e) {
    const auto n = e.nativeErrorCode();
    if (n == QStringLiteral("1062")) return fail(DbErrorCode::Conflict, "FORWARD_NODE_DUPLICATE");
    if (e.type() == QSqlError::ConnectionError) return fail(DbErrorCode::Unavailable, "FORWARD_NODE_DB_UNAVAILABLE");
    return fail(DbErrorCode::Internal, "FORWARD_NODE_DB_ERROR");
}
bool validId(QStringView id) {
    static const QRegularExpression p(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    return p.matchView(id).hasMatch();
}
bool validFingerprint(const QString &v) {
    static const QRegularExpression p(QStringLiteral("^[0-9a-f]{64}$"));
    return p.match(v).hasMatch();
}
}
class MySqlForwardNodeTrustRepository::Impl {
public:
    explicit Impl(QString n) : name(std::move(n)) {}
    ~Impl() { db.close(); db = QSqlDatabase(); removeMySqlDatabase(name); }
    ThreadBoundResource owner;
    QString name;
    QSqlDatabase db;
};
MySqlForwardNodeTrustRepository::MySqlForwardNodeTrustRepository(std::unique_ptr<Impl> p) : m_impl(std::move(p)) {}
MySqlForwardNodeTrustRepository::~MySqlForwardNodeTrustRepository() = default;
DbResult<std::unique_ptr<MySqlForwardNodeTrustRepository>> MySqlForwardNodeTrustRepository::connect(
    const MySqlProbeConfig &c, QStringView password)
{
    using R = DbResult<std::unique_ptr<MySqlForwardNodeTrustRepository>>;
    if (!MySqlConnectionProbe::isDriverAvailable() || c.host.isEmpty() || !c.port || c.databaseName.isEmpty() || c.username.isEmpty())
        return R::failure(fail(DbErrorCode::Unavailable, "FORWARD_NODE_DB_CONFIG"));
    auto p = std::make_unique<Impl>(QStringLiteral("forward-node-trust-") + QUuid::createUuid().toString(QUuid::WithoutBraces));
    p->db = registerMySqlDatabase(p->name);
    p->db.setHostName(c.host); p->db.setPort(c.port); p->db.setDatabaseName(c.databaseName); p->db.setConnectOptions(c.connectOptions);
    if (!p->db.open(c.username, password.toString())) return R::failure(sqlFail(p->db.lastError()));
    QSqlQuery tz(p->db);
    if (!tz.exec(QStringLiteral("SET time_zone = '+00:00'"))) return R::failure(sqlFail(tz.lastError()));
    return R::success(std::unique_ptr<MySqlForwardNodeTrustRepository>(new MySqlForwardNodeTrustRepository(std::move(p))));
}
DbResult<std::optional<identity::ForwardNodeCredential>> MySqlForwardNodeTrustRepository::find(QStringView node)
{
    using R = DbResult<std::optional<identity::ForwardNodeCredential>>;
    auto access = m_impl->owner.verifyAccess(QStringLiteral("mysql-forward-node-trust"));
    if (!access) return R::failure(access.error());
    if (!validId(node)) return R::failure(fail(DbErrorCode::InvalidData, "FORWARD_NODE_INVALID"));
    QSqlQuery q(m_impl->db);
    q.prepare(QStringLiteral("SELECT machine_identity_id,certificate_sha256,enabled,managed,row_version,authz_version,created_at,updated_at FROM forward_node_credentials WHERE node_id=?"));
    q.addBindValue(node.toString());
    if (!q.exec()) return R::failure(sqlFail(q.lastError()));
    if (!q.next()) return R::success(std::nullopt);
    identity::ForwardNodeCredential v;
    v.nodeId = node.toString(); v.machineIdentityId = q.value(0).toString(); v.certificateSha256 = q.value(1).toString();
    v.enabled = q.value(2).toBool(); v.managed = q.value(3).toBool();
    v.rowVersion = q.value(4).toULongLong(); v.authzVersion = q.value(5).toULongLong();
    v.createdAtUtc = q.value(6).toDateTime(); v.createdAtUtc.setTimeSpec(Qt::UTC);
    v.updatedAtUtc = q.value(7).toDateTime(); v.updatedAtUtc.setTimeSpec(Qt::UTC);
    if (!validId(v.machineIdentityId) || !validFingerprint(v.certificateSha256) || !v.rowVersion || !v.authzVersion || !v.createdAtUtc.isValid() || !v.updatedAtUtc.isValid())
        return R::failure(fail(DbErrorCode::InvalidData, "FORWARD_NODE_CORRUPT"));
    QSqlQuery grants(m_impl->db);
    grants.prepare(QStringLiteral("SELECT project_id,enabled,row_version FROM forward_node_project_grants WHERE node_id=? ORDER BY project_id LIMIT 1025"));
    grants.addBindValue(v.nodeId);
    if (!grants.exec()) return R::failure(sqlFail(grants.lastError()));
    while (grants.next()) {
        identity::ForwardNodeProjectGrant g{grants.value(0).toString(), grants.value(1).toBool(), grants.value(2).toULongLong()};
        if (!validId(g.projectId) || !g.rowVersion || g.rowVersion > v.rowVersion || v.grants.size() >= 1024)
            return R::failure(fail(DbErrorCode::InvalidData, "FORWARD_NODE_GRANTS_CORRUPT"));
        v.grants.append(g);
    }
    // A caller outside a transaction must not consume grants from a different
    // credential generation. Later use still needs the live authorization fence.
    QSqlQuery stamp(m_impl->db);
    stamp.prepare(QStringLiteral("SELECT row_version,authz_version FROM forward_node_credentials WHERE node_id=?"));
    stamp.addBindValue(v.nodeId);
    if (!stamp.exec()) return R::failure(sqlFail(stamp.lastError()));
    if (!stamp.next() || stamp.value(0).toULongLong() != v.rowVersion || stamp.value(1).toULongLong() != v.authzVersion)
        return R::failure(fail(DbErrorCode::Conflict, "FORWARD_NODE_READ_CHANGED"));
    return R::success(std::move(v));
}
DbResult<identity::ForwardNodeCredential> MySqlForwardNodeTrustRepository::replace(const identity::ForwardNodeMutation &m)
{
    using R = DbResult<identity::ForwardNodeCredential>;
    auto access = m_impl->owner.verifyAccess(QStringLiteral("mysql-forward-node-trust"));
    if (!access) return R::failure(access.error());
    const auto &v = m.desired;
    if (!validId(v.nodeId) || !validId(v.machineIdentityId) || !validId(m.actorId) || !validFingerprint(v.certificateSha256)
        || v.grants.size() > 1024 || m.expectedRowVersion == std::numeric_limits<quint64>::max()
        || (!m.expectedRowVersion && (v.enabled || v.managed)))
        return R::failure(fail(DbErrorCode::InvalidData, "FORWARD_NODE_INVALID"));
    QSet<QString> projects;
    bool anyEnabled = false;
    for (const auto &g : v.grants) {
        if (!validId(g.projectId) || projects.contains(g.projectId)) return R::failure(fail(DbErrorCode::InvalidData, "FORWARD_NODE_GRANT_INVALID"));
        projects.insert(g.projectId); anyEnabled |= g.enabled;
    }
    if (v.enabled && (!v.managed || !anyEnabled)) return R::failure(fail(DbErrorCode::InvalidData, "FORWARD_NODE_ENABLE_INVALID"));
    auto &db = m_impl->db;
    if (!db.transaction()) return R::failure(sqlFail(db.lastError()));
    const auto rollback = [&db](DbError e) {
        if (!db.rollback()) db.close();
        return R::failure(std::move(e));
    };
    QSqlQuery q(db);
    q.prepare(QStringLiteral("SELECT machine_identity_id,certificate_sha256,enabled,row_version,authz_version FROM forward_node_credentials WHERE node_id=? FOR UPDATE"));
    q.addBindValue(v.nodeId);
    if (!q.exec()) return rollback(sqlFail(q.lastError()));
    const bool exists = q.next();
    const quint64 oldRow = exists ? q.value(3).toULongLong() : 0;
    const quint64 oldAuthz = exists ? q.value(4).toULongLong() : 0;
    if (oldRow != m.expectedRowVersion || (exists && (!oldRow || !oldAuthz)) || oldAuthz == std::numeric_limits<quint64>::max())
        return rollback(fail(DbErrorCode::Conflict, "FORWARD_NODE_CAS"));
    if (exists && (q.value(0).toString() != v.machineIdentityId || q.value(1).toString() != v.certificateSha256)
        && (q.value(2).toBool() || v.enabled)) return rollback(fail(DbErrorCode::Conflict, "FORWARD_NODE_ROTATE_ENABLED"));
    const quint64 nextRow = oldRow + 1, nextAuthz = oldAuthz + 1;
    QSqlQuery write(db);
    if (exists) write.prepare(QStringLiteral("UPDATE forward_node_credentials SET machine_identity_id=?,certificate_sha256=?,enabled=?,managed=?,row_version=?,authz_version=?,updated_at=UTC_TIMESTAMP(6) WHERE node_id=? AND row_version=?"));
    else write.prepare(QStringLiteral("INSERT INTO forward_node_credentials(machine_identity_id,certificate_sha256,enabled,managed,row_version,authz_version,updated_at,node_id,created_at) VALUES(?,?,?,?,?,?,UTC_TIMESTAMP(6),?,UTC_TIMESTAMP(6))"));
    write.addBindValue(v.machineIdentityId); write.addBindValue(v.certificateSha256); write.addBindValue(v.enabled); write.addBindValue(v.managed);
    write.addBindValue(nextRow); write.addBindValue(nextAuthz); write.addBindValue(v.nodeId);
    if (exists) write.addBindValue(oldRow);
    if (!write.exec()) return rollback(sqlFail(write.lastError()));
    if (write.numRowsAffected() != 1) return rollback(fail(DbErrorCode::Conflict, "FORWARD_NODE_CAS"));
    QSqlQuery remove(db); remove.prepare(QStringLiteral("DELETE FROM forward_node_project_grants WHERE node_id=?")); remove.addBindValue(v.nodeId);
    if (!remove.exec()) return rollback(sqlFail(remove.lastError()));
    for (const auto &g : v.grants) {
        QSqlQuery insert(db);
        insert.prepare(QStringLiteral("INSERT INTO forward_node_project_grants(node_id,project_id,enabled,row_version,created_at,updated_at) VALUES(?,?,?,?,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))"));
        insert.addBindValue(v.nodeId); insert.addBindValue(g.projectId); insert.addBindValue(g.enabled); insert.addBindValue(nextRow);
        if (!insert.exec()) return rollback(sqlFail(insert.lastError()));
    }
    identity::audit::AuditEvent event;
    event.actorId = m.actorId; event.action = QStringLiteral("forward_node_trust_replace");
    event.subjectType = QStringLiteral("node"); event.subjectId = v.nodeId; event.outcome = QStringLiteral("success");
    event.occurredAtUtc = QDateTime::currentDateTimeUtc(); event.context = m.auditContext;
    event.details = {{QStringLiteral("enabled"), v.enabled}, {QStringLiteral("rowVersion"), QString::number(nextRow)},
                     {QStringLiteral("previousRowVersion"), QString::number(oldRow)}, {QStringLiteral("authzVersion"), QString::number(nextAuthz)},
                     {QStringLiteral("count"), int(v.grants.size())}};
    const auto audit = appendAuditWithinTransaction(db, event);
    if (!audit) return rollback(audit.error());
    const auto result = find(v.nodeId);
    if (!result) return rollback(result.error());
    if (!result.value()) return rollback(fail(DbErrorCode::Internal, "FORWARD_NODE_ROW_MISSING"));
    if (!db.commit()) {
        db.close();
        return R::failure(fail(DbErrorCode::CommitResultUnknown, "FORWARD_NODE_COMMIT_UNKNOWN"));
    }
    return R::success(*result.value());
}
}
