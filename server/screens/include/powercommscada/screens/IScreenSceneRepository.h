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
