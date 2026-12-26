# 传输契约层：只有传输无关的类型与接口，不引入任何具体 HTTP 实现。
# 除组合根之外的业务模块只应依赖本目标，从而在构建层面保证"传输可替换"。
#
# 公开头文件一并登记为源文件：AUTOMOC 只扫描源文件同名头或本目标源列表中的头，
# 头文件位于独立 include 目录时若不登记，Q_OBJECT 的 moc 不会生成（链接期才会报错）。
add_library(powercommscada_transport STATIC
    include/powercommscada/transport/HttpTypes.h
    include/powercommscada/transport/IHttpTransport.h
    include/powercommscada/transport/IWebSocketPeer.h
    src/HttpTypes.cpp
)
target_include_directories(powercommscada_transport PUBLIC include)
target_link_libraries(powercommscada_transport PUBLIC Qt6::Core)

# Keep Boost types and socket ownership behind the shared network boundary.
add_library(powercommscada_transport_beast STATIC
    include/powercommscada/transport/BeastHttpTransport.h
    src/BeastHttpTransport.cpp
)
target_link_libraries(powercommscada_transport_beast
    PUBLIC powercommscada_transport
    PRIVATE powercomm_network Qt6::Network
)

add_library(powercommscada_transport_qttlsframe STATIC
    include/powercommscada/transport/QtTlsFrameServer.h
    src/QtTlsFrameServer.cpp
)
target_include_directories(powercommscada_transport_qttlsframe PUBLIC include)
target_link_libraries(powercommscada_transport_qttlsframe PUBLIC Qt6::Core Qt6::Network)
