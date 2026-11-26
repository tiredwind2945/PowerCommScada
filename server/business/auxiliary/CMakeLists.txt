add_library(powercommscada_auxiliary_engineering STATIC
    include/powercommscada/business/auxiliary/EngineeringPlanner.h
    src/EngineeringPrivate.h
    src/AuxiliaryStructurePlanner.cpp
    src/AuxiliaryRuntimePlanner.cpp
    src/AuxiliaryLayoutPlanner.cpp
    src/AuxiliarySchematicPlanner.cpp
    src/AuxiliaryLocationsPlanner.cpp
)
target_include_directories(powercommscada_auxiliary_engineering PUBLIC include)
target_link_libraries(powercommscada_auxiliary_engineering
    PUBLIC powercommscada_project
    PRIVATE powercomm_pointtable Qt6::Network
)
