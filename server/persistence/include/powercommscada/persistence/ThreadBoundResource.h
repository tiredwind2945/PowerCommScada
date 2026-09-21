#pragma once

#include "powercommscada/persistence/DbContracts.h"

#include <QThread>

namespace powercommscada::persistence {

/// 数据库连接/事务对象的线程归属守卫。实际适配器在每次访问前调用 verifyAccess()。
class ThreadBoundResource
{
public:
    ThreadBoundResource();

    Q_DISABLE_COPY_MOVE(ThreadBoundResource)

    bool isOwnerThread() const;
    DbResult<void> verifyAccess(QStringView resourceName) const;

private:
    QThread *m_ownerThread = nullptr;
};

}  // namespace powercommscada::persistence
