# Format parsing only; no SCADA identity, database, runtime or protocol objects.
add_library(powercomm_pointtable STATIC
    src/PointTableImport.cpp src/XlsxPointTable.cpp src/XlsPointTable.cpp
    include/powercomm/pointtable/PointTableImport.h
    include/powercomm/pointtable/XlsxPointTable.h include/powercomm/pointtable/XlsPointTable.h)
target_include_directories(powercomm_pointtable PUBLIC include)
target_link_libraries(powercomm_pointtable PUBLIC Qt6::Core PRIVATE ZLIB::ZLIB)
