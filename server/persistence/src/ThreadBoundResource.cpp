#include "powercommscada/persistence/ThreadBoundResource.h"

namespace powercommscada::persistence {

ThreadBoundResource::ThreadBoundResource()
    : m_ownerThread(QThread::currentThread())
{
}

bool ThreadBoundResource::isOwnerThread() const
{
    return QThread::currentThread() == m_ownerThread;
}

DbResult<void> ThreadBoundResource::verifyAccess(QStringView resourceName) const
{
    if (isOwnerThread())
        return DbResult<void>::success();

    return DbResult<void>::failure(DbError{
        DbErrorCode::ThreadViolation,
        QStringLiteral("数据库资源只能在创建它的执行线程中使用"),
        resourceName.isEmpty() ? QStringLiteral("DB_THREAD_AFFINITY")
                               : QStringLiteral("DB_THREAD_AFFINITY:%1").arg(resourceName),
        false,
    });
}

}  // namespace powercommscada::persistence
