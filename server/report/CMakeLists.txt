add_library(powercommscada_report STATIC src/Report.cpp src/Workbook.cpp)
target_include_directories(powercommscada_report PUBLIC include)
target_link_libraries(powercommscada_report PUBLIC Qt6::Core powercommscada_persistence PRIVATE ZLIB::ZLIB OpenSSL::Crypto)
