# Pure Forward wire values; no acquisition, SCADA business, SQL or QObject runtime.
add_library(powercomm_forwardwire STATIC src/RuntimePartitionPlan.cpp src/RuntimeBundle.cpp src/RuntimeBundleTransfer.cpp src/PartitionDataFrame.cpp src/RuntimeBundleBudget.cpp src/LocalRuntimeFrame.cpp src/LocalRuntimeModelTransfer.cpp src/LocalMemoryLog.cpp)
target_include_directories(powercomm_forwardwire PUBLIC include)
target_sources(powercomm_forwardwire PRIVATE src/PointCoverageCatalog.cpp)
target_link_libraries(powercomm_forwardwire PUBLIC Qt6::Core powercomm_controlwire)

# Local socket transport is separate from the wire codec so existing remote
# paths need not instantiate it.
add_library(powercomm_local_transport STATIC src/LocalRuntimeConnection.cpp
    include/powercomm/forwardwire/LocalRuntimeConnection.h)
target_include_directories(powercomm_local_transport PUBLIC include)
target_link_libraries(powercomm_local_transport PUBLIC powercomm_forwardwire Qt6::Core Qt6::Network)
