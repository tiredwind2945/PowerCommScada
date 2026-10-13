#pragma once

#include <QSqlDatabase>

namespace powercommscada::persistence::mysql {
// Qt 6.10 QMYSQL updates a process-wide, non-atomic driver counter in its
// constructor/destructor. Only driver registration/removal is serialized;
// each connection is still opened, queried and closed on its owning thread.
QSqlDatabase registerMySqlDatabase(const QString &connectionName);
void removeMySqlDatabase(const QString &connectionName);
} // namespace powercommscada::persistence::mysql
