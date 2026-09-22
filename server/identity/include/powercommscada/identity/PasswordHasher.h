#pragma once

#include <QByteArray>
#include <QString>
#include <QStringView>

#include <optional>

namespace powercommscada::identity {

/// Pepper 由部署密钥域提供，不得与密码摘要记录存放在同一数据库或工程包中。
class IPasswordPepperProvider
{
public:
    virtual ~IPasswordPepperProvider() = default;

    virtual std::optional<QByteArray> resolve(QStringView pepperRef) const = 0;
};

struct PasswordHashPolicy
{
    int iterations = 600000;
    qsizetype saltBytes = 16;
    qsizetype derivedKeyBytes = 32;
    qsizetype maxPasswordUtf8Bytes = 4096;
    QString pepperRef = QStringLiteral("identity.password.pepper.v1");
};

/// 可持久化、可迁移的密码摘要记录；password 和 pepper 本身永不进入该结构。
struct StoredPasswordHash
{
    QString algorithm;
    int formatVersion = 0;
    int iterations = 0;
    QByteArray salt;
    QByteArray derivedKey;
    QString pepperRef;
};

enum class PasswordHashError
{
    None,
    InvalidPolicy,
    InvalidPassword,
    PepperUnavailable,
    DerivationFailed,
};

struct PasswordHashCreation
{
    PasswordHashError error = PasswordHashError::None;
    std::optional<StoredPasswordHash> record;

    bool succeeded() const { return error == PasswordHashError::None && record.has_value(); }
};

enum class PasswordVerification
{
    Match,
    Mismatch,
    InvalidPassword,
    UnsupportedRecord,
    PepperUnavailable,
    DerivationFailed,
};

/// 版本 1 使用 HMAC-SHA-256(pepper, password) 作为 PBKDF2-HMAC-SHA-256 输入。
/// 该类只做 CPU 密集型摘要计算，调用方必须把它放入受限任务池。
class PasswordHasher
{
public:
    explicit PasswordHasher(PasswordHashPolicy policy = {});

    PasswordHashCreation create(QStringView password,
                                const IPasswordPepperProvider &peppers) const;
    PasswordVerification verify(QStringView password, const StoredPasswordHash &record,
                                const IPasswordPepperProvider &peppers) const;
    bool supports(const StoredPasswordHash &record) const;
    bool needsRehash(const StoredPasswordHash &record) const;

    static QString algorithmId();
    static int formatVersion();

private:
    bool policyIsValid() const;
    bool recordIsSupported(const StoredPasswordHash &record) const;
    std::optional<QByteArray> passwordBytes(QStringView password) const;
    QByteArray randomSalt() const;

    PasswordHashPolicy policy_;
};

}  // namespace powercommscada::identity
