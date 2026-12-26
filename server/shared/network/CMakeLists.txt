add_library(powercomm_network STATIC
    include/powercomm/network/NetworkRuntime.h
    src/NetworkRuntime.cpp
    src/Channel.cpp
    src/HttpSession.cpp
    src/TlsSession.cpp
)
target_include_directories(powercomm_network PUBLIC include)
target_link_libraries(powercomm_network PRIVATE Boost::headers Threads::Threads OpenSSL::SSL OpenSSL::Crypto)
target_compile_definitions(powercomm_network PRIVATE BOOST_ALL_NO_LIB)
set_target_properties(powercomm_network PROPERTIES AUTOMOC OFF AUTORCC OFF)
if(WIN32)
    target_compile_definitions(powercomm_network PRIVATE _WIN32_WINNT=0x0A00 NOMINMAX)
    target_link_libraries(powercomm_network PRIVATE ws2_32 mswsock)
endif()
if(MSVC)
    target_compile_options(powercomm_network PRIVATE /bigobj)
endif()
