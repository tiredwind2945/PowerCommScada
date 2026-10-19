# Pure wire values only. No SCADA business/runtime/persistence dependency.
add_library(powercomm_controlwire INTERFACE)
target_include_directories(powercomm_controlwire INTERFACE include)
target_link_libraries(powercomm_controlwire INTERFACE Qt6::Core)
