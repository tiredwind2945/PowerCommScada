#pragma once

#include "powercommscada/transport/HttpTypes.h"

#include <QByteArray>
#include <QHash>
#include <QStringList>
#include <QStringView>
#include <memory>

namespace PowerComm::WebDelivery { class WebBuildManifest; }

namespace powercommscada::app {

/// 只提供经过宿主清单及摘要核验的内嵌 Web 资源；授权仍由业务接口决定。
class WebShellHttpApi final
{
public:
    WebShellHttpApi();
    ~WebShellHttpApi();

    bool buildValid() const;
    QString buildError() const;
    QStringList documentRoutes() const;
    QHash<QString, QByteArray> assets() const;
    transport::HttpResponse asset(const QString &url) const;

    transport::HttpResponse index() const;
private:
    std::unique_ptr<PowerComm::WebDelivery::WebBuildManifest> m_build;
    QString m_buildError;
};

}  // namespace powercommscada::app
