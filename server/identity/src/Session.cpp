#include "powercommscada/identity/Session.h"

#include <QCryptographicHash>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QUuid>

#include <algorithm>
#include <utility>

namespace powercommscada::identity {
namespace {

bool fail(QString message, QString *error)
{
    if (error)
        *error = std::move(message);
    return false;
}

QByteArray randomBytes(qsizetype size)
{
    QByteArray result(size, Qt::Uninitialized);
    quint64 block = 0;
    for (qsizetype index = 0; index < size; ++index) {
        if (index % static_cast<qsizetype>(sizeof(block)) == 0)
            block = QRandomGenerator::system()->generate64();
        result[index] = static_cast<char>(block & 0xffU);
        block >>= 8U;
    }
    return result;
}

void secureWipe(QByteArray &value)
{
    volatile char *bytes = value.data();
    for (qsizetype index = 0; index < value.size(); ++index)
        bytes[index] = 0;
    value.clear();
}

bool utc(const QDateTime &value)
{
    return value.isValid() && value.timeSpec() == Qt::UTC;
}

}  // namespace

SessionTokenService::SessionTokenService(SessionPolicy policy)
    : policy_(policy)
{
}

QDateTime SessionTokenService::noTimeoutMarker()
{
    return QDateTime(QDate(9999, 12, 31), QTime(0, 0), Qt::UTC);
}

std::optional<IssuedSession> SessionTokenService::issue(
    const UserAccount &user, const QDateTime &nowUtc) const
{
    QString validation;
    if (!policyIsValid() || !user.enabled || !validateUserAccount(user, &validation)
        || !utc(nowUtc)) {
        return std::nullopt;
    }

    QByteArray random = randomBytes(policy_.tokenBytes);
    const QString rawToken = QString::fromLatin1(
        random.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
    secureWipe(random);
    const auto tokenHash = hashToken(rawToken);
    if (!tokenHash.has_value())
        return std::nullopt;

    IssuedSession result;
    result.rawToken = rawToken;
    result.record.sessionId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    result.record.userId = user.userId;
    result.record.tokenHash = *tokenHash;
    result.record.authzVersionAtIssue = user.authzVersion;
    result.record.createdAtUtc = nowUtc;
    result.record.lastActivityAtUtc = nowUtc;
    // Temporary pre-release policy: no login timeout. The existing non-null
    // database/API timestamps use a distant compatibility marker.
    result.record.absoluteExpiresAtUtc = noTimeoutMarker();
    result.record.idleExpiresAtUtc = result.record.absoluteExpiresAtUtc;
    return result;
}

std::optional<QByteArray> SessionTokenService::hashToken(QStringView rawToken)
{
    QByteArray encoded = rawToken.toLatin1();
    if (encoded.size() != 43) {
        secureWipe(encoded);
        return std::nullopt;
    }
    QByteArray decoded = QByteArray::fromBase64(
        encoded, QByteArray::Base64UrlEncoding | QByteArray::AbortOnBase64DecodingErrors);
    if (decoded.size() != 32
        || decoded.toBase64(QByteArray::Base64UrlEncoding
                            | QByteArray::OmitTrailingEquals) != encoded) {
        secureWipe(decoded);
        secureWipe(encoded);
        return std::nullopt;
    }
    QByteArray hash = QCryptographicHash::hash(encoded, QCryptographicHash::Sha256);
    secureWipe(decoded);
    secureWipe(encoded);
    return hash;
}

SessionState SessionTokenService::evaluate(const SessionRecord &session,
                                           const UserAccount &user,
                                           const QDateTime &nowUtc) const
{
    QString validation;
    if (!policyIsValid() || !utc(nowUtc)
        || !validateSessionRecord(session, &validation)
        || !validateUserAccount(user, &validation) || session.userId != user.userId) {
        return SessionState::Invalid;
    }
    if (session.revokedAtUtc.isValid())
        return SessionState::Revoked;
    if (!user.enabled)
        return SessionState::UserDisabled;
    if (session.absoluteExpiresAtUtc != noTimeoutMarker() && nowUtc >= session.absoluteExpiresAtUtc)
        return SessionState::AbsoluteExpired;
    if (session.idleExpiresAtUtc != noTimeoutMarker() && nowUtc >= session.idleExpiresAtUtc)
        return SessionState::IdleExpired;
    if (session.authzVersionAtIssue != user.authzVersion)
        return SessionState::AuthzChanged;
    return SessionState::Active;
}

QDateTime SessionTokenService::nextIdleExpiry(const SessionRecord &session,
                                              const QDateTime &activityUtc) const
{
    if (!policyIsValid() || !utc(activityUtc)
        || activityUtc < session.lastActivityAtUtc
        || (session.absoluteExpiresAtUtc != noTimeoutMarker()
            && activityUtc >= session.absoluteExpiresAtUtc)) {
        return {};
    }
    // Promote only a still-valid older session. Expired and revoked tokens are
    // never revived when installing the temporary pre-release policy.
    if (session.idleExpiresAtUtc != noTimeoutMarker() && activityUtc >= session.idleExpiresAtUtc)
        return {};
    return noTimeoutMarker();
}

bool SessionTokenService::policyIsValid() const
{
    return policy_.tokenBytes == 32 && policy_.idleTimeoutSeconds > 0
           && policy_.absoluteTimeoutSeconds >= policy_.idleTimeoutSeconds
           && policy_.absoluteTimeoutSeconds <= 7 * 24 * 60 * 60;
}

bool validateSessionRecord(const SessionRecord &session, QString *error)
{
    static const QRegularExpression idPattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    static const QRegularExpression reasonPattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    if (!idPattern.match(session.sessionId).hasMatch()
        || !idPattern.match(session.userId).hasMatch()) {
        return fail(QStringLiteral("会话和用户 ID 必须是稳定 ASCII 标识"), error);
    }
    if (session.tokenHash.size() != 32 || session.authzVersionAtIssue == 0
        || session.rowVersion == 0) {
        return fail(QStringLiteral("会话令牌摘要或版本无效"), error);
    }
    if (!utc(session.createdAtUtc) || !utc(session.lastActivityAtUtc)
        || !utc(session.idleExpiresAtUtc) || !utc(session.absoluteExpiresAtUtc)
        || session.lastActivityAtUtc < session.createdAtUtc
        || session.idleExpiresAtUtc <= session.lastActivityAtUtc
        || session.absoluteExpiresAtUtc < session.idleExpiresAtUtc) {
        return fail(QStringLiteral("会话时间必须为 UTC 且顺序有效"), error);
    }
    if (session.revokedAtUtc.isValid()) {
        if (!utc(session.revokedAtUtc) || session.revokedAtUtc < session.createdAtUtc
            || !reasonPattern.match(session.revokeReason).hasMatch()) {
            return fail(QStringLiteral("会话撤销时间或原因无效"), error);
        }
    } else if (!session.revokeReason.isEmpty()) {
        return fail(QStringLiteral("未撤销会话不能带撤销原因"), error);
    }
    return true;
}

}  // namespace powercommscada::identity
