#pragma once

#include "powercommscada/equipment/IEquipmentRepository.h"
#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"

namespace powercommscada::persistence::mysql {

class MySqlEquipmentRepository final : public equipment::IEquipmentRepository
{
public:
    ~MySqlEquipmentRepository() override;
    MySqlEquipmentRepository(const MySqlEquipmentRepository &) = delete;
    MySqlEquipmentRepository &operator=(const MySqlEquipmentRepository &) = delete;

    static DbResult<std::unique_ptr<MySqlEquipmentRepository>> connect(
        const MySqlProbeConfig &config, QStringView password);
    DbResult<std::optional<equipment::EquipmentDirectoryRecord>> find(
        QStringView projectId, QStringView revisionId) override;
    DbResult<std::optional<equipment::EquipmentDirectoryRecord>> findPublished(
        QStringView projectId) override;
    DbResult<std::optional<equipment::EquipmentOperationRecord>> findOperation(
        QStringView projectId, QStringView operationId) override;
    DbResult<equipment::EquipmentSaveResult> saveDraft(
        const equipment::EquipmentDirectoryRecord &candidate,
        quint64 expectedDirectoryRowVersion, quint64 expectedRevisionRowVersion,
        QStringView operationId, QStringView actorUserId,
        std::function<bool()> authorize = {}) override;

private:
    class Impl;
    explicit MySqlEquipmentRepository(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> m_impl;
};

} // namespace powercommscada::persistence::mysql
