#pragma once

#include <QDateTime>
#include <QHash>
#include <QMutex>
#include <QString>
#include <QStringView>
#include <QVector>

namespace powercommscada::identity {

struct LoginAttemptPolicy
{
    qsizetype accountFailureLimit = 5;
    qint64 accountObservationSeconds = 15 * 60;
    qint64 accountBlockSeconds = 5 * 60;
    qsizetype sourceFailureLimit = 20;
    qint64 sourceObservationSeconds = 5 * 60;
    qint64 sourceBlockSeconds = 5 * 60;
    qsizetype maximumAccountBuckets = 10000;
    qsizetype maximumSourceBuckets = 10000;
};

enum class LoginAttemptDecision
{
    Allowed,
    AccountLimited,
    SourceLimited,
    CapacityExceeded,
    InvalidInput,
};

/// 登录尝试限制的应用层端口。首版可使用进程内实现；多实例部署时由组合根
/// 注入共享实现，认证服务不依赖具体存储技术。
class ILoginAttemptLimiter
{
public:
    virtual ~ILoginAttemptLimiter() = default;

    virtual LoginAttemptDecision check(QStringView normalizedUsername,
                                       QStringView sourceKey,
                                       const QDateTime &nowUtc) = 0;
    virtual LoginAttemptDecision recordFailure(QStringView normalizedUsername,
                                               QStringView sourceKey,
                                               const QDateTime &nowUtc) = 0;
    virtual void recordSuccess(QStringView normalizedUsername,
                               const QDateTime &nowUtc) = 0;
};

/// 进程内的首版双桶限制器。账号桶防分布式猜测，来源桶防单来源扫号；
/// 两者必须分别通过，不能合并为可绕过的 username+source 单桶。
class LoginAttemptLimiter final : public ILoginAttemptLimiter
{
public:
    explicit LoginAttemptLimiter(LoginAttemptPolicy policy = {});

    LoginAttemptDecision check(QStringView normalizedUsername,
                               QStringView sourceKey,
                               const QDateTime &nowUtc) override;
    LoginAttemptDecision recordFailure(QStringView normalizedUsername,
                                       QStringView sourceKey,
                                       const QDateTime &nowUtc) override;
    void recordSuccess(QStringView normalizedUsername,
                       const QDateTime &nowUtc) override;

private:
    struct Bucket
    {
        QVector<qint64> failureEpochMilliseconds;
        qint64 blockedUntilEpochMilliseconds = 0;
    };

    bool policyIsValid() const;
    static bool accountKeyIsValid(QStringView value);
    static bool sourceKeyIsValid(QStringView value);
    static void pruneBucket(Bucket &bucket, qint64 nowMilliseconds,
                            qint64 observationMilliseconds);
    void removeExpiredBuckets(qint64 nowMilliseconds);
    LoginAttemptDecision decisionLocked(const QString &accountKey,
                                        const QString &sourceKey,
                                        qint64 nowMilliseconds);

    LoginAttemptPolicy m_policy;
    QMutex m_mutex;
    QHash<QString, Bucket> m_accountBuckets;
    QHash<QString, Bucket> m_sourceBuckets;
};

}  // namespace powercommscada::identity
