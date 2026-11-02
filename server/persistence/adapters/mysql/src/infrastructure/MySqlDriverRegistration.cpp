#include "MySqlDriverRegistration.h"

#include <QMutex>
#include <QMutexLocker>

namespace powercommscada::persistence::mysql {
namespace {
QMutex &driverRegistrationMutex()
{
    static QMutex mutex;
    return mutex;
}
}
QSqlDatabase registerMySqlDatabase(const QString &connectionName)
{
    QMutexLocker lock(&driverRegistrationMutex());
    // addDatabase constructs the driver before Qt takes its registry lock.
    return QSqlDatabase::addDatabase(QStringLiteral("QMYSQL"), connectionName);
}
void removeMySqlDatabase(const QString &connectionName)
{
    QMutexLocker lock(&driverRegistrationMutex());
    // Callers have released all local database/query handles. The registry's
    // final copy is destroyed inside removeDatabase, under this same mutex.
    QSqlDatabase::removeDatabase(connectionName);
}
} // namespace powercommscada::persistence::mysql
