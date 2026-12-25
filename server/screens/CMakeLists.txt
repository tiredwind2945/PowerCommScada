powercommscada_add_module(powercommscada_screens)

set(_terminals "${PROJECT_SOURCE_DIR}/contracts/screens/v1/terminals.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_terminals}")
file(READ "${_terminals}" SCREEN_TERMINALS)
configure_file(src/ScreenTerminals.h.in "${CMAKE_CURRENT_BINARY_DIR}/ScreenTerminals.h" @ONLY)
target_include_directories(powercommscada_screens PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")

target_sources(powercommscada_screens PRIVATE
    include/powercommscada/screens/ScreenScene.h
    include/powercommscada/screens/StandardMeasurement.h
    include/powercommscada/screens/ScreenComposition.h
    include/powercommscada/screens/IScreenSceneRepository.h
    src/ScreenScene.cpp src/CadBackground.cpp src/CollectorScene.cpp)
target_link_libraries(powercommscada_screens PUBLIC powercommscada_persistence powercommscada_equipment)
