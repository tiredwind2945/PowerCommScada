#pragma once

#include "powercommscada/persistence/DbContracts.h"
#include "powercommscada/screens/ScreenScene.h"

#include <QList>
#include <optional>
#include <functional>

namespace powercommscada::screens {

class IScreenSceneRepository
{
public:
    virtual ~IScreenSceneRepository() = default;
    virtual persistence::DbResult<ScreenBatchOperation> saveBatch(const ScreenBatchRequest &, std::function<bool()> = {})
    { return persistence::DbResult<ScreenBatchOperation>::failure({persistence::DbErrorCode::Unavailable, QStringLiteral("批量画面保存不可用"), QStringLiteral("SCREEN_BATCH_UNAVAILABLE"), false}); }
    virtual persistence::DbResult<std::optional<ScreenBatchOperation>> batchOperation(QStringView, QStringView)
    { return persistence::DbResult<std::optional<ScreenBatchOperation>>::failure({persistence::DbErrorCode::Unavailable, QStringLiteral("批量画面核查不可用"), QStringLiteral("SCREEN_BATCH_UNAVAILABLE"), false}); }

    virtual persistence::DbResult<std::optional<ScreenSceneRecord>> find(
        QStringView projectId, QStringView revisionId, QStringView screenId) = 0;
    /// Returns at most MaximumRevisionScreens, failing if persisted data exceed it.
    virtual persistence::DbResult<QList<ScreenSceneRecord>> list(
        QStringView projectId, QStringView revisionId) = 0;
    /// expectedScreenRowVersion=0 creates; otherwise edits using both CAS values.
    /// Only a current-baseline draft may be edited. The committed revision version
    /// is incremented, making previously generated runtime artifacts stale.
    virtual persistence::DbResult<ScreenSaveResult> saveDraft(
        const ScreenSceneRecord &record, quint64 expectedScreenRowVersion,
        quint64 expectedRevisionRowVersion, std::function<bool()> authorize = {}) = 0;
};

}  // namespace powercommscada::screens
