#include "powercommscada/identity/LoginAttemptLimiter.h"

#include <QMutexLocker>
#include <QRegularExpression>

#include <algorithm>

namespace powercommscada::identity {
namespace {

bool utc(const QDateTime &value)
{
    return value.isValid() && value.timeSpec() == Qt::UTC;
}

qint64 milliseconds(qint64 seconds)
{
    return seconds * 1000;
}

}  // namespace

LoginAttemptLimiter::LoginAttemptLimiter(LoginAttemptPolicy policy)
    : m_policy(policy)
{
}

LoginAttemptDecision LoginAttemptLimiter::check(
    QStringView normalizedUsername, QStringView sourceKey,
    const QDateTime &nowUtc)
{
    if (!policyIsValid() || !accountKeyIsValid(normalizedUsername)
        || !sourceKeyIsValid(sourceKey) || !utc(nowUtc)) {
        return LoginAttemptDecision::InvalidInput;
    }

    QMutexLocker locker(&m_mutex);
    const qint64 nowMilliseconds = nowUtc.toMSecsSinceEpoch();
    removeExpiredBuckets(nowMilliseconds);
    return decisionLocked(normalizedUsername.toString(), sourceKey.toString(),
                          nowMilliseconds);
}

LoginAttemptDecision LoginAttemptLimiter::recordFailure(
    QStringView normalizedUsername, QStringView sourceKey,
    const QDateTime &nowUtc)
{
    if (!policyIsValid() || !accountKeyIsValid(normalizedUsername)
        || !sourceKeyIsValid(sourceKey) || !utc(nowUtc)) {
        return LoginAttemptDecision::InvalidInput;
    }

    const QString account = normalizedUsername.toString();
    const QString source = sourceKey.toString();
    const qint64 nowMilliseconds = nowUtc.toMSecsSinceEpoch();
    QMutexLocker locker(&m_mutex);
    removeExpiredBuckets(nowMilliseconds);

    const bool needsAccount = !m_accountBuckets.contains(account);
    const bool needsSource = !m_sourceBuckets.contains(source);
    if ((needsAccount && m_accountBuckets.size() >= m_policy.maximumAccountBuckets)
        || (needsSource && m_sourceBuckets.size() >= m_policy.maximumSourceBuckets)) {
        return LoginAttemptDecision::CapacityExceeded;
    }

    Bucket &accountBucket = m_accountBuckets[account];
    Bucket &sourceBucket = m_sourceBuckets[source];
    accountBucket.failureEpochMilliseconds.push_back(nowMilliseconds);
    sourceBucket.failureEpochMilliseconds.push_back(nowMilliseconds);

    if (accountBucket.failureEpochMilliseconds.size()
        >= m_policy.accountFailureLimit) {
        accountBucket.blockedUntilEpochMilliseconds = std::max(
            accountBucket.blockedUntilEpochMilliseconds,
            nowMilliseconds + milliseconds(m_policy.accountBlockSeconds));
    }
    if (sourceBucket.failureEpochMilliseconds.size()
        >= m_policy.sourceFailureLimit) {
        sourceBucket.blockedUntilEpochMilliseconds = std::max(
            sourceBucket.blockedUntilEpochMilliseconds,
            nowMilliseconds + milliseconds(m_policy.sourceBlockSeconds));
    }
    return decisionLocked(account, source, nowMilliseconds);
}

void LoginAttemptLimiter::recordSuccess(QStringView normalizedUsername,
                                        const QDateTime &nowUtc)
{
    if (!policyIsValid() || !accountKeyIsValid(normalizedUsername) || !utc(nowUtc))
        return;

    QMutexLocker locker(&m_mutex);
    removeExpiredBuckets(nowUtc.toMSecsSinceEpoch());
    m_accountBuckets.remove(normalizedUsername.toString());
    // 来源桶保留：一次成功不能抹掉该来源此前针对其他账号的失败扫描。
}

bool LoginAttemptLimiter::policyIsValid() const
{
    constexpr qint64 kMaximumWindowSeconds = 30 * 24 * 60 * 60;
    constexpr qsizetype kMaximumFailures = 100000;
    constexpr qsizetype kMaximumBuckets = 1000000;
    return m_policy.accountFailureLimit > 0
           && m_policy.accountFailureLimit <= kMaximumFailures
           && m_policy.accountObservationSeconds > 0
           && m_policy.accountObservationSeconds <= kMaximumWindowSeconds
           && m_policy.accountBlockSeconds > 0
           && m_policy.accountBlockSeconds <= kMaximumWindowSeconds
           && m_policy.sourceFailureLimit > 0
           && m_policy.sourceFailureLimit <= kMaximumFailures
           && m_policy.sourceObservationSeconds > 0
           && m_policy.sourceObservationSeconds <= kMaximumWindowSeconds
           && m_policy.sourceBlockSeconds > 0
           && m_policy.sourceBlockSeconds <= kMaximumWindowSeconds
           && m_policy.maximumAccountBuckets > 0
           && m_policy.maximumAccountBuckets <= kMaximumBuckets
           && m_policy.maximumSourceBuckets > 0
           && m_policy.maximumSourceBuckets <= kMaximumBuckets;
}

bool LoginAttemptLimiter::accountKeyIsValid(QStringView value)
{
    if (value.isEmpty() || value.size() > 128)
        return false;
    for (const QChar character : value) {
        if (character.category() == QChar::Other_Control)
            return false;
    }
    return true;
}

bool LoginAttemptLimiter::sourceKeyIsValid(QStringView value)
{
    static const QRegularExpression pattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:/@-]{0,255}$"));
    return pattern.match(value).hasMatch();
}

void LoginAttemptLimiter::pruneBucket(Bucket &bucket, qint64 nowMilliseconds,
                                      qint64 observationMilliseconds)
{
    const qint64 oldestAllowed = nowMilliseconds - observationMilliseconds;
    auto firstKept = std::remove_if(
        bucket.failureEpochMilliseconds.begin(),
        bucket.failureEpochMilliseconds.end(),
        [oldestAllowed](qint64 failure) { return failure <= oldestAllowed; });
    bucket.failureEpochMilliseconds.erase(firstKept,
                                          bucket.failureEpochMilliseconds.end());
    if (bucket.blockedUntilEpochMilliseconds <= nowMilliseconds)
        bucket.blockedUntilEpochMilliseconds = 0;
}

void LoginAttemptLimiter::removeExpiredBuckets(qint64 nowMilliseconds)
{
    for (auto iterator = m_accountBuckets.begin(); iterator != m_accountBuckets.end();) {
        pruneBucket(iterator.value(), nowMilliseconds,
                    milliseconds(m_policy.accountObservationSeconds));
        if (iterator->failureEpochMilliseconds.isEmpty()
            && iterator->blockedUntilEpochMilliseconds == 0) {
            iterator = m_accountBuckets.erase(iterator);
        } else {
            ++iterator;
        }
    }
    for (auto iterator = m_sourceBuckets.begin(); iterator != m_sourceBuckets.end();) {
        pruneBucket(iterator.value(), nowMilliseconds,
                    milliseconds(m_policy.sourceObservationSeconds));
        if (iterator->failureEpochMilliseconds.isEmpty()
            && iterator->blockedUntilEpochMilliseconds == 0) {
            iterator = m_sourceBuckets.erase(iterator);
        } else {
            ++iterator;
        }
    }
}

LoginAttemptDecision LoginAttemptLimiter::decisionLocked(
    const QString &accountKey, const QString &sourceKey,
    qint64 nowMilliseconds)
{
    const auto account = m_accountBuckets.constFind(accountKey);
    if (account != m_accountBuckets.cend()
        && account->blockedUntilEpochMilliseconds > nowMilliseconds) {
        return LoginAttemptDecision::AccountLimited;
    }
    const auto source = m_sourceBuckets.constFind(sourceKey);
    if (source != m_sourceBuckets.cend()
        && source->blockedUntilEpochMilliseconds > nowMilliseconds) {
        return LoginAttemptDecision::SourceLimited;
    }
    return LoginAttemptDecision::Allowed;
}

}  // namespace powercommscada::identity
