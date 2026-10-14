#pragma once

#include "powercommscada/transport/HttpTypes.h"

#include <QByteArray>
#include <QStringView>

namespace powercommscada::app {

/// 内置、无外部运行时依赖的首个 Web shell 垂直切片。
/// 只负责登录、会话恢复、工作区分流和占位外壳；所有授权仍由服务端决定。
class WebShellHttpApi final
{
public:
    enum class HomeAsset {
        Brand, Buildings, Monitor, Gear, Wrench, User,
        ArrowRight, ArrowRightWhite, Info
    };

    WebShellHttpApi();

    transport::HttpResponse index() const;
    transport::HttpResponse stylesheet() const;
    transport::HttpResponse script() const;
    transport::HttpResponse channelScript() const;
    transport::HttpResponse channelStylesheet() const;
    transport::HttpResponse cadLayoutWorker() const;
    transport::HttpResponse homeAsset(HomeAsset asset) const;

private:
    static transport::HttpResponse resource(QStringView path,
                                            QByteArray contentType,
                                            bool document);
};

}  // namespace powercommscada::app
