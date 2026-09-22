#include "powercommscada/app/SecretProvider.h"

#include <QRegularExpression>

#include <utility>

namespace powercommscada::app {
namespace {

void wipe(QByteArray &value)
{
    value.detach();
    value.fill('\0');
    value.clear();
}

SecretResolution failure(SecretResolveError error, QString diagnosticCode)
{
    return SecretResolution{error, std::nullopt, std::move(diagnosticCode)};
}

}  // namespace

SecretValue::SecretValue(QByteArray value)
    : m_value(std::move(value))
{
}

SecretValue::~SecretValue()
{
    clear();
}

SecretValue::SecretValue(SecretValue &&other) noexcept
    : m_value(std::move(other.m_value))
{
}

SecretValue &SecretValue::operator=(SecretValue &&other) noexcept
{
    if (this == &other)
        return *this;
    clear();
    m_value = std::move(other.m_value);
    return *this;
}

void SecretValue::clear()
{
    wipe(m_value);
}

SecretResolution EnvironmentSecretProvider::resolve(QStringView secretRef) const
{
    if (!isValidReference(secretRef)) {
        return failure(SecretResolveError::InvalidReference,
                       QStringLiteral("SECRET_REF_INVALID"));
    }
    const QByteArray variable = secretRef.mid(4).toLatin1();
    if (!qEnvironmentVariableIsSet(variable.constData())) {
        return failure(SecretResolveError::Missing,
                       QStringLiteral("SECRET_ENV_MISSING"));
    }
    return SecretResolution{
        SecretResolveError::None,
        SecretValue(qgetenv(variable.constData())),
        QStringLiteral("SECRET_RESOLVED")};
}

bool EnvironmentSecretProvider::isValidReference(QStringView secretRef)
{
    static const QRegularExpression pattern(
        QStringLiteral("^env:[A-Za-z_][A-Za-z0-9_]{0,127}$"));
    return pattern.match(secretRef).hasMatch();
}

}  // namespace powercommscada::app
