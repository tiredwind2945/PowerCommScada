powercommscada_add_module(powercommscada_equipment equipment)

target_sources(powercommscada_equipment PRIVATE
    include/powercommscada/equipment/EquipmentDirectory.h
    include/powercommscada/equipment/IEquipmentRepository.h
    src/EquipmentDirectory.cpp)
target_link_libraries(powercommscada_equipment PUBLIC powercommscada_persistence)

target_link_libraries(powercommscada_equipment PUBLIC powercommscada_identity)
