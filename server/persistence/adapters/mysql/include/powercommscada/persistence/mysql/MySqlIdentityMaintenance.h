#pragma once
#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"
#include "powercommscada/identity/IdentityAccount.h"
#include "powercommscada/identity/PasswordHasher.h"
#include <memory>
#include <QDateTime>

namespace powercommscada::persistence::mysql {

/// 同一实例身份服务与离线恢复共享数据库会话锁。连接不得跨线程。
class MySqlIdentityMaintenance final {
public:
    ~MySqlIdentityMaintenance();
    static DbResult<std::unique_ptr<MySqlIdentityMaintenance>> acquire(
        const MySqlProbeConfig &config, QStringView password);
    /// 检查连接仍持有实例锁；失锁后该维护对象永久拒绝使用。
    DbResult<void> verifyLease();
    /// 离线查询管理员 CAS 版本；不读取或返回任何口令摘要。
    DbResult<identity::UserAccount> inspectAdministrator();
    DbResult<void> recoverAdministrator(quint64 expectedRowVersion,
        const identity::StoredPasswordHash &password, const QDateTime &nowUtc);
private:
    class Impl;
    explicit MySqlIdentityMaintenance(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> m_impl;
};
}
