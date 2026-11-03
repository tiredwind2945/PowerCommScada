powercommscada_add_module(powercommscada_screens screens)

target_sources(powercommscada_screens PRIVATE
    include/powercommscada/screens/ScreenScene.h
    include/powercommscada/screens/IScreenSceneRepository.h
    src/ScreenScene.cpp src/CadBackground.cpp src/CollectorScene.cpp)
target_link_libraries(powercommscada_screens PUBLIC powercommscada_persistence powercommscada_equipment)
