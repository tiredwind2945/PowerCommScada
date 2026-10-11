#pragma once

#include <QDateTime>
#include <QJsonObject>
#include <QSqlDatabase>
#include <QStringList>
#include "../../storagepolicy.h"

namespace PowerCommForwarder {

class SqliteStoragePolicy final {
public:
    using Result = StoragePolicy::Result;
    static bool migrate(QSqlDatabase db, QString *error);
    static Result inspect(QSqlDatabase db, const QString &directory, const QStringList &queueFiles,
                          const QDateTime &at = QDateTime::currentDateTimeUtc(),
                          const QStringList &extraProtectedRevisionIds = {});
    static Result update(QSqlDatabase db, const QJsonObject &policy, const QString &expectedDraft,
                         const QString &expectedPolicy, const QString &trace,
                         const QString &directory, const QStringList &queueFiles,
                         const QDateTime &at = QDateTime::currentDateTimeUtc(),
                         const QStringList &extraProtectedRevisionIds = {});
    static Result maintain(QSqlDatabase db, const QString &expectedDraft, const QString &expectedPolicy,
                           const QString &trace, const QString &directory, const QStringList &queueFiles,
                           const QDateTime &at = QDateTime::currentDateTimeUtc(),
                           const QStringList &extraProtectedRevisionIds = {});
    static Result automaticConfiguration(QSqlDatabase db);
    static Result maintainAutomatic(QSqlDatabase db, const QString &expectedDraft, const QString &expectedPolicy,
                                    const QString &trace, const QString &directory, const QStringList &queueFiles,
                                    const QDateTime &at = QDateTime::currentDateTimeUtc(),
                                    const QStringList &extraProtectedRevisionIds = {});
};

} // namespace PowerCommForwarder
