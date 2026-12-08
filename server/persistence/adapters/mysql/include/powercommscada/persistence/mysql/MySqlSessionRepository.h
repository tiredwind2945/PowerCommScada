#pragma once

#include "powercommscada/identity/ISessionRepository.h"
#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"

#include <functional>
#include <memory>
#include <optional>

namespace powercommscada::persistence::mysql {

class MySqlSessionRepository final : public identity::ISessionRepository
{
public:
    ~MySqlSessionRepository() override;

    MySqlSessionRepository(const MySqlSessionRepository &) = delete;
    MySqlSessionRepository &operator=(const MySqlSessionRepository &) = delete;

    static DbResult<std::unique_ptr<MySqlSessionRepository>> connect(
        const MySqlProbeConfig &config, QStringView password);
    DbResult<void> enableConnectionRecovery(std::function<std::optional<QString>()> resolvePassword);

    DbResult<identity::SessionRecord> create(
        const identity::SessionRecord &session) override;
    DbResult<std::optional<identity::SessionRecord>> findByTokenHash(
        QByteArrayView tokenHash) override;
    DbResult<std::optional<identity::SessionRecord>> findById(QStringView sessionId) override;
    DbResult<identity::SessionRecord> recordActivity(
        QStringView sessionId, quint64 expectedRowVersion,
        const QDateTime &activityUtc, const QDateTime &idleExpiresAtUtc) override;
    DbResult<identity::SessionRecord> revokeByTokenHash(
        QByteArrayView tokenHash, const QDateTime &revokedAtUtc,
        QStringView reason) override;
    DbResult<quint64> revokeAllForUser(
        QStringView userId, const QDateTime &revokedAtUtc,
        QStringView reason) override;

private:
    class Impl;
    explicit MySqlSessionRepository(std::unique_ptr<Impl> impl);

    DbResult<std::optional<identity::SessionRecord>> findBySessionId(
        QStringView sessionId);

    std::unique_ptr<Impl> m_impl;
};

}  // namespace powercommscada::persistence::mysql
