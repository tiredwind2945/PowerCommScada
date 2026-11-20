#pragma once

#include "powercommscada/control/IControlRepository.h"
#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"

namespace powercommscada::persistence::mysql {
class MySqlControlRepository final : public control::IControlRepository
{
public:
    ~MySqlControlRepository() override;
    MySqlControlRepository(const MySqlControlRepository &) = delete;
    MySqlControlRepository &operator=(const MySqlControlRepository &) = delete;
    static DbResult<std::unique_ptr<MySqlControlRepository>> connect(
        const MySqlProbeConfig &config, QStringView password);
    DbResult<std::optional<control::ControlTargetSet>> findTargets(QStringView projectId, QStringView revisionId) override;
    DbResult<std::optional<control::ControlTargetSet>> findPublishedTargets(QStringView projectId) override;
    DbResult<std::optional<control::ControlTarget>> findPublishedTarget(QStringView projectId, QStringView targetId) override;
    DbResult<control::ControlTargetPage> targetPage(QStringView projectId, QStringView revisionId,
        QStringView equipmentId, QStringView afterTargetId, quint64 expectedSetVersion, int limit,
        std::function<bool(const control::ControlTarget &)> visible) override;
    DbResult<control::ControlConfigurationReceipt> patchDraft(const control::ControlConfigurationPatch &,QStringView,
        std::function<bool()>,std::function<bool(const control::ControlTarget &)>) override;
    DbResult<std::optional<control::ControlConfigurationReceipt>> findPatchOperation(QStringView,QStringView,QStringView) override;
    DbResult<std::optional<control::ControlTargetSet>> findTargetOperation(
        QStringView projectId, QStringView operationId, QStringView actorId) override;
    DbResult<control::ControlTargetSet> saveDraft(const control::ControlTargetSet &candidate,
        quint64 expectedSetVersion, quint64 expectedRevisionVersion, QStringView operationId,
        QStringView actorId, std::function<bool()> authorize = {}) override;
    DbResult<std::optional<control::ControlCommand>> findCommand(QStringView projectId, QStringView commandId) override;
    DbResult<std::optional<control::ControlCommand>> findByIdempotency(
        QStringView projectId, QStringView actorId, QStringView key) override;
    DbResult<QVector<control::ControlCommand>> listCommands(QStringView projectId, int limit) override;
    DbResult<QVector<control::ControlCommand>> pendingFeedback(QStringView projectId = {}) override;
    DbResult<bool> commandInterlockReleased(QStringView,QStringView) override;
    DbResult<QVector<control::ControlRecoveryRecord>> recoveryRecords(QStringView,QStringView) override;
    DbResult<std::optional<control::ControlRecoveryRecord>> findRelease(QStringView,QStringView) override;
    DbResult<control::ControlRecoveryRecord> saveRecoveryRecord(const control::ControlRecoveryRecord &,quint64,std::function<bool()> = {}) override;
    DbResult<void> saveExecutionEvidence(const control::ControlCommand &,const QJsonObject &,std::function<bool()> = {}) override;
    DbResult<control::ControlCommand> createCommand(const control::ControlCommand &command,
        int maxPending, std::function<bool()> authorize = {}) override;
    DbResult<control::ControlCommand> transitionCommand(const control::ControlCommand &next,
        quint64 expectedRowVersion, std::function<bool()> authorize = {}) override;
    DbResult<quint64> reconcileInterrupted(const QDateTime &nowUtc) override;
private:
    class Impl;
    explicit MySqlControlRepository(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> m_impl;
};
} // namespace powercommscada::persistence::mysql
