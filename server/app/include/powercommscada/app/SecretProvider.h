#pragma once

#include <QByteArray>
#include <QByteArrayView>
#include <QString>
#include <QStringView>

#include <optional>

namespace powercommscada::app {

class SecretValue final
{
public:
    explicit SecretValue(QByteArray value = {});
    ~SecretValue();

    SecretValue(const SecretValue &) = delete;
    SecretValue &operator=(const SecretValue &) = delete;
    SecretValue(SecretValue &&other) noexcept;
    SecretValue &operator=(SecretValue &&other) noexcept;

    QByteArrayView bytes() const { return QByteArrayView(m_value); }
    bool isEmpty() const { return m_value.isEmpty(); }

private:
    void clear();
    QByteArray m_value;
};

enum class SecretResolveError
{
    None,
    InvalidReference,
    Missing,
    BackendUnavailable,
};

struct SecretResolution
{
    SecretResolveError error = SecretResolveError::None;
    std::optional<SecretValue> value;
    QString diagnosticCode;

    bool succeeded() const
    {
        return error == SecretResolveError::None && value.has_value();
    }
};

class ISecretProvider
{
public:
    virtual ~ISecretProvider() = default;
    virtual SecretResolution resolve(QStringView secretRef) const = 0;
};

/// 首个部署提供器。引用格式固定为 env:VARIABLE_NAME；配置文件仅保存引用，
/// 环境变量的值不得进入日志、错误消息或普通工程包。Windows 不能可靠表达
/// “已设置的空环境变量”，空数据库口令必须由数据库配置显式声明。
class EnvironmentSecretProvider final : public ISecretProvider
{
public:
    SecretResolution resolve(QStringView secretRef) const override;
    static bool isValidReference(QStringView secretRef);
};

}  // namespace powercommscada::app
