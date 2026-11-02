add_executable(powercommscada-migrate-mysql main.cpp)
target_link_libraries(powercommscada-migrate-mysql PRIVATE
    Qt6::Core Qt6::Sql powercommscada_persistence_mysql)
install(TARGETS powercommscada-migrate-mysql RUNTIME DESTINATION bin COMPONENT Scada)
