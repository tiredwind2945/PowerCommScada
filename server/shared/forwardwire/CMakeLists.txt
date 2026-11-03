# Pure Forward wire values; no acquisition, SCADA business, SQL or QObject runtime.
add_library(powercomm_forwardwire STATIC src/RuntimePartitionPlan.cpp src/RuntimeBundle.cpp src/RuntimeBundleTransfer.cpp src/PartitionDataFrame.cpp src/RuntimeBundleBudget.cpp)
target_include_directories(powercomm_forwardwire PUBLIC include)
target_link_libraries(powercomm_forwardwire PUBLIC Qt6::Core)
