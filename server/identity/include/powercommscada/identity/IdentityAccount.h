#pragma once

#include "powercommscada/identity/PasswordHasher.h"

#include <QDateTime>
#include <QString>
#include <QStringView>

namespace powercommscada::identity {

struct UserAccount
{
    QString userId;
    QString username;
    QString normalizedUsername;
    QString displayName;
    bool enabled = true;
    bool passwordChangeRequired = false;
    quint64 authzVersion = 1;
    quint64 rowVersion = 1;
    QDateTime createdAtUtc;
    QDateTime updatedAtUtc;

    bool operator==(const UserAccount &other) const;
};

struct LoginIdentityRecord
{
    UserAccount user;
    StoredPasswordHash password;
};

/// 用户名使用 NFKC、去除两端空白并大小写折叠；密码绝不经过该函数。
QString normalizeUsername(QStringView username);
bool validateUserAccount(const UserAccount &user, QString *error = nullptr);
bool validateLoginIdentityRecord(const LoginIdentityRecord &record,
                                 QString *error = nullptr);

}  // namespace powercommscada::identity
