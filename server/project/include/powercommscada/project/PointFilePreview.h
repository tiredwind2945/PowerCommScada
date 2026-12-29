#pragma once
#include <QJsonObject>

namespace powercommscada::project {
// Reads the uploaded source only. The import plan and applied settings stay untouched.
QJsonObject engineeringPointFilePreview(const QJsonObject &file, const QString &channelId,
                                        const QJsonObject &query, QString *error);
}
