powercommscada_add_module(powercommscada_equipment)

set(_auxiliary_profiles "${PROJECT_SOURCE_DIR}/contracts/equipment/v1/auxiliary-monitoring-profiles.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_auxiliary_profiles}")
file(READ "${_auxiliary_profiles}" AUXILIARY_MONITORING_PROFILES)
configure_file(src/AuxiliaryMonitoringProfiles.h.in "${CMAKE_CURRENT_BINARY_DIR}/AuxiliaryMonitoringProfiles.h" @ONLY)
target_include_directories(powercommscada_equipment PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")

set(_auxiliary_spatial "${PROJECT_SOURCE_DIR}/contracts/equipment/v1/auxiliary-spatial.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_auxiliary_spatial}")
file(READ "${_auxiliary_spatial}" AUXILIARY_SPATIAL_CATALOG)
configure_file(src/AuxiliarySpatialCatalog.h.in "${CMAKE_CURRENT_BINARY_DIR}/AuxiliarySpatialCatalog.h" @ONLY)

set(_card_templates "${PROJECT_SOURCE_DIR}/contracts/equipment/v1/card-template-catalog.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_card_templates}")
file(READ "${_card_templates}" CARD_TEMPLATE_CATALOG)
configure_file(src/CardTemplateCatalog.h.in "${CMAKE_CURRENT_BINARY_DIR}/CardTemplateCatalog.h" @ONLY)

target_sources(powercommscada_equipment PRIVATE
    include/powercommscada/equipment/EquipmentDirectory.h
    include/powercommscada/equipment/IEquipmentRepository.h
    src/EquipmentDirectory.cpp src/AuxiliaryMonitoring.cpp src/CardTemplate.cpp
    src/RuntimeStatisticsConfig.cpp include/powercommscada/equipment/RuntimeStatisticsConfig.h)
target_link_libraries(powercommscada_equipment PUBLIC powercommscada_persistence powercommscada_identity)
target_sources(powercommscada_equipment PRIVATE src/EquipmentScope.cpp
    include/powercommscada/equipment/EquipmentScope.h include/powercommscada/equipment/IEquipmentScopeRepository.h)
