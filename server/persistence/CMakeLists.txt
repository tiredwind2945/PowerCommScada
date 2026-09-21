powercommscada_add_module(powercommscada_persistence persistence)

target_sources(powercommscada_persistence PRIVATE
    include/powercommscada/persistence/DbContracts.h
    include/powercommscada/persistence/MigrationPlan.h
    include/powercommscada/persistence/ThreadBoundResource.h
    src/MigrationPlan.cpp
    src/ThreadBoundResource.cpp
)

add_subdirectory(adapters/mysql)
