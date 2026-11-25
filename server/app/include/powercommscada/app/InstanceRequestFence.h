#pragma once
#include "powercommscada/app/InstanceConfigurationStore.h"
#include "powercommscada/transport/QtHttpTransport.h"

namespace powercommscada::app {
inline void installInstanceRequestFence(transport::QtHttpTransport &http, QString directory,
    QString instanceId, QString business, QString version) {
    http.setRequestFence([store=InstanceConfigurationStore(std::move(directory)),instanceId=std::move(instanceId),business=std::move(business),version=std::move(version)]
        (const transport::HttpRequest &request,std::optional<transport::HttpResponse> *rejection)->std::shared_ptr<void>{
        if(request.method=="GET"||request.method=="HEAD"||request.method=="OPTIONS"
            ||request.path.startsWith("/api/v1/auth/")||request.path=="/api/v1/web/business/reselect")return {};
        auto lock=store.configurationLock(false);
        const auto code=!lock?"WEB_BUSINESS_BUSY":!store.runtimeMatches(instanceId,business,version)?"WEB_BUSINESS_SWITCHING":"";
        if(*code){auto response=transport::HttpResponse::json({{"code",code},{"message",QStringLiteral("业务正在切换，请重新登录核验后操作")}},lock?409:503);
            response.headers.push_back({"Cache-Control","no-store"});*rejection=std::move(response);return {};}
        return lock;
    });
}
}
