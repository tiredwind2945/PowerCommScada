# Framework model adaptation shared by the two process compositions. No SCADA
# business dependency and no acquisition runtime created by this library.
add_library(powercomm_forwardmodel STATIC src/RuntimeBundleModel.cpp src/Iec61850Resources.cpp)
target_include_directories(powercomm_forwardmodel PUBLIC include)
target_link_libraries(powercomm_forwardmodel PUBLIC powercomm_forwardwire PowerComm::App)
