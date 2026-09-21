#pragma once

#include "powercommscada/persistence/DbContracts.h"
#include "powercommscada/project/Project.h"

#include <optional>

namespace powercommscada::project {

class IProjectRepository
{
public:
    virtual ~IProjectRepository() = default;

    virtual persistence::DbResult<Project> create(const Project &project) = 0;
    virtual persistence::DbResult<std::optional<Project>> findById(
        QStringView projectId) = 0;
    virtual persistence::DbResult<Project> rename(QStringView projectId,
                                                   quint64 expectedRowVersion,
                                                   QStringView newName) = 0;
};

}  // namespace powercommscada::project
