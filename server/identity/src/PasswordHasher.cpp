#include "powercommscada/identity/PasswordHasher.h"

#include <QCryptographicHash>
#include <QMessageAuthenticationCode>
#include <QPasswordDigestor>
#include <QRandomGenerator>
#include <QRegularExpression>

#include <limits>
#include <utility>

namespace powercommscada::identity {
namespace {

constexpr int kMinimumCreationIterations = 600000;
constexpr int kMaximumSupportedIterations = 10000000;
constexpr qsizetype kMinimumSaltBytes = 16;
constexpr qsizetype kMaximumSaltBytes = 64;
constexpr qsizetype kVersionOneDerivedKeyBytes = 32;

bool isValidPepperRef(QStringView value)
{
    static const QRegularExpression pattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:/-]{0,159}$"));
    return pattern.match(value).hasMatch();
}

void secureWipe(QByteArray &value)
{
    value.detach();
    volatile char *data = value.data();
    for (qsizetype index = 0; index < value.size(); ++index)
        data[index] = 0;
    value.clear();
}

bool constantTimeEquals(QByteArrayView left, QByteArrayView right)
{
    if (left.size() != right.size())
        return false;

    volatile unsigned char difference = 0;
    for (qsizetype index = 0; index < left.size(); ++index) {
        difference |= static_cast<unsigned char>(left[index])
                      ^ static_cast<unsigned char>(right[index]);
    }
    return difference == 0;
}

QByteArray derive(QByteArray &passwordUtf8, const QByteArray &salt, int iterations,
                  qsizetype derivedKeyBytes, QByteArray &pepper)
{
    QByteArray peppered = QMessageAuthenticationCode::hash(
        QByteArrayView(passwordUtf8), QByteArrayView(pepper), QCryptographicHash::Sha256);
    secureWipe(passwordUtf8);

    QByteArray result = QPasswordDigestor::deriveKeyPbkdf2(
        QCryptographicHash::Sha256, peppered, salt, iterations,
        static_cast<quint64>(derivedKeyBytes));
    secureWipe(peppered);
    return result;
}

}  // namespace

PasswordHasher::PasswordHasher(PasswordHashPolicy policy)
    : policy_(std::move(policy))
{
}

PasswordHashCreation PasswordHasher::create(
    QStringView password, const IPasswordPepperProvider &peppers) const
{
    if (!policyIsValid())
        return {PasswordHashError::InvalidPolicy, std::nullopt};

    std::optional<QByteArray> encodedPassword = passwordBytes(password);
    if (!encodedPassword.has_value())
        return {PasswordHashError::InvalidPassword, std::nullopt};

    std::optional<QByteArray> pepper = peppers.resolve(policy_.pepperRef);
    if (!pepper.has_value() || pepper->isEmpty()) {
        if (pepper.has_value())
            secureWipe(*pepper);
        secureWipe(*encodedPassword);
        return {PasswordHashError::PepperUnavailable, std::nullopt};
    }

    StoredPasswordHash record;
    record.algorithm = algorithmId();
    record.formatVersion = formatVersion();
    record.iterations = policy_.iterations;
    record.salt = randomSalt();
    record.pepperRef = policy_.pepperRef;
    record.derivedKey = derive(*encodedPassword, record.salt, record.iterations,
                               policy_.derivedKeyBytes, *pepper);
    secureWipe(*pepper);

    if (record.derivedKey.size() != policy_.derivedKeyBytes)
        return {PasswordHashError::DerivationFailed, std::nullopt};
    return {PasswordHashError::None, std::move(record)};
}

PasswordVerification PasswordHasher::verify(
    QStringView password, const StoredPasswordHash &record,
    const IPasswordPepperProvider &peppers) const
{
    std::optional<QByteArray> encodedPassword = passwordBytes(password);
    if (!encodedPassword.has_value())
        return PasswordVerification::InvalidPassword;
    if (!recordIsSupported(record)) {
        secureWipe(*encodedPassword);
        return PasswordVerification::UnsupportedRecord;
    }

    std::optional<QByteArray> pepper = peppers.resolve(record.pepperRef);
    if (!pepper.has_value() || pepper->isEmpty()) {
        if (pepper.has_value())
            secureWipe(*pepper);
        secureWipe(*encodedPassword);
        return PasswordVerification::PepperUnavailable;
    }

    QByteArray candidate = derive(*encodedPassword, record.salt, record.iterations,
                                  record.derivedKey.size(), *pepper);
    secureWipe(*pepper);
    if (candidate.size() != record.derivedKey.size()) {
        secureWipe(candidate);
        return PasswordVerification::DerivationFailed;
    }

    const bool matches = constantTimeEquals(candidate, record.derivedKey);
    secureWipe(candidate);
    return matches ? PasswordVerification::Match : PasswordVerification::Mismatch;
}

bool PasswordHasher::supports(const StoredPasswordHash &record) const
{
    return recordIsSupported(record);
}

bool PasswordHasher::needsRehash(const StoredPasswordHash &record) const
{
    if (!recordIsSupported(record) || !policyIsValid())
        return true;

    return record.iterations < policy_.iterations || record.salt.size() < policy_.saltBytes
           || record.derivedKey.size() < policy_.derivedKeyBytes
           || record.pepperRef != policy_.pepperRef;
}

QString PasswordHasher::algorithmId()
{
    return QStringLiteral("pbkdf2-hmac-sha256+pepper-hmac-sha256");
}

int PasswordHasher::formatVersion()
{
    return 1;
}

bool PasswordHasher::policyIsValid() const
{
    return policy_.iterations >= kMinimumCreationIterations
           && policy_.iterations <= kMaximumSupportedIterations
           && policy_.saltBytes >= kMinimumSaltBytes
           && policy_.saltBytes <= kMaximumSaltBytes
           && policy_.derivedKeyBytes == kVersionOneDerivedKeyBytes
           && policy_.maxPasswordUtf8Bytes >= 1
           && policy_.maxPasswordUtf8Bytes <= std::numeric_limits<int>::max()
           && isValidPepperRef(policy_.pepperRef);
}

bool PasswordHasher::recordIsSupported(const StoredPasswordHash &record) const
{
    return record.algorithm == algorithmId() && record.formatVersion == formatVersion()
           && record.iterations > 0
           && record.iterations <= kMaximumSupportedIterations
           && record.salt.size() >= kMinimumSaltBytes
           && record.salt.size() <= kMaximumSaltBytes
           && record.derivedKey.size() == kVersionOneDerivedKeyBytes
           && isValidPepperRef(record.pepperRef);
}

std::optional<QByteArray> PasswordHasher::passwordBytes(QStringView password) const
{
    if (password.isEmpty())
        return std::nullopt;

    QByteArray encoded = password.toString().toUtf8();
    if (encoded.isEmpty() || encoded.size() > policy_.maxPasswordUtf8Bytes) {
        secureWipe(encoded);
        return std::nullopt;
    }
    return encoded;
}

QByteArray PasswordHasher::randomSalt() const
{
    QByteArray salt(policy_.saltBytes, Qt::Uninitialized);
    quint64 randomBlock = 0;
    for (qsizetype index = 0; index < salt.size(); ++index) {
        if (index % static_cast<qsizetype>(sizeof(randomBlock)) == 0)
            randomBlock = QRandomGenerator::system()->generate64();
        salt[index] = static_cast<char>(randomBlock & 0xffU);
        randomBlock >>= 8U;
    }
    return salt;
}

}  // namespace powercommscada::identity
