add_library(powercommscada_persistence_mysql STATIC
    include/powercommscada/persistence/mysql/MySqlConnectionProbe.h
    include/powercommscada/persistence/mysql/MySqlDialect.h
    include/powercommscada/persistence/mysql/MySqlMigrationRunner.h
    include/powercommscada/persistence/mysql/MySqlMigrations.h
    include/powercommscada/persistence/mysql/MySqlProjectRepository.h
    src/MySqlConnectionProbe.cpp
    src/MySqlDialect.cpp
    src/MySqlMigrationRunner.cpp
    src/MySqlMigrations.cpp
    src/MySqlProjectRepository.cpp
)

target_include_directories(powercommscada_persistence_mysql PUBLIC include)
target_link_libraries(powercommscada_persistence_mysql
    PUBLIC powercommscada_persistence powercommscada_project
    PRIVATE Qt6::Sql
)

set(_powercommscada_mysql_migration
    "${CMAKE_CURRENT_SOURCE_DIR}/../../migrations/mysql/0001_project.sql")
set_source_files_properties("${_powercommscada_mysql_migration}" PROPERTIES
    QT_RESOURCE_ALIAS "0001_project.sql")
qt_add_resources(powercommscada_persistence_mysql
    "powercommscada_mysql_migrations"
    PREFIX "/powercommscada/migrations/mysql"
    FILES "${_powercommscada_mysql_migration}"
)
