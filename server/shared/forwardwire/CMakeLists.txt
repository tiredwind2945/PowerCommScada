# Pure Forward wire values; no acquisition, SCADA business, SQL or QObject runtime.
add_library(powercomm_forwardwire INTERFACE)
target_include_directories(powercomm_forwardwire INTERFACE include)
target_link_libraries(powercomm_forwardwire INTERFACE Qt6::Core)
