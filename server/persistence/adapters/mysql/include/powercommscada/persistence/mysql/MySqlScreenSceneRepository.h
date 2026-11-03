#pragma once

#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"
#include "powercommscada/screens/IScreenSceneRepository.h"

#include <memory>
#include <QSet>

namespace powercommscada::persistence::mysql {

class MySqlScreenSceneRepository final : public screens::IScreenSceneRepository
{
public:
    ~MySqlScreenSceneRepository() override;
    MySqlScreenSceneRepository(const MySqlScreenSceneRepository &) = delete;
    MySqlScreenSceneRepository &operator=(const MySqlScreenSceneRepository &) = delete;
    static DbResult<std::unique_ptr<MySqlScreenSceneRepository>> connect(
        const MySqlProbeConfig &config, QStringView password);
    DbResult<std::optional<screens::ScreenSceneRecord>> find(
        QStringView projectId, QStringView revisionId, QStringView screenId) override;
    DbResult<QList<screens::ScreenSceneRecord>> list(
        QStringView projectId, QStringView revisionId) override;
    DbResult<screens::ScreenSaveResult> saveDraft(
        const screens::ScreenSceneRecord &record, quint64 expectedScreenRowVersion,
        quint64 expectedRevisionRowVersion, std::function<bool()> authorize = {}) override;

    DbResult<screens::ScreenBatchOperation> saveBatch(const screens::ScreenBatchRequest &, std::function<bool()> authorize = {}) override;
    DbResult<std::optional<screens::ScreenBatchOperation>> batchOperation(QStringView projectId, QStringView operationId) override;
private:
    DbResult<screens::ScreenSaveResult> saveDraftInternal(const screens::ScreenSceneRecord &, quint64, quint64, std::function<bool()>, bool, const QSet<QString> &);

    class Impl;
    explicit MySqlScreenSceneRepository(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> m_impl;
};

}  // namespace powercommscada::persistence::mysql
