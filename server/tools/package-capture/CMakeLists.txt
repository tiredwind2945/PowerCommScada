add_executable(powercommscada-package-capture main.cpp)
target_link_libraries(powercommscada-package-capture PRIVATE
    Qt6::Core powercommscada_persistence_mysql powercommscada_project OpenSSL::Crypto)
install(TARGETS powercommscada-package-capture RUNTIME DESTINATION bin COMPONENT Scada)
