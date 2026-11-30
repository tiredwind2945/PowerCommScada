#include "powercommscada/app/SystemInfoHttpApi.h"
namespace powercommscada::app {
using namespace session_http;
QFuture<transport::HttpResponse> SystemInfoHttpApi::read(const transport::HttpRequest &r,bool metrics) {
    const auto context=responseContext(r);
    if(r.method!=u"GET"||!r.body.isEmpty()||(!metrics&&!r.query.isEmpty())||
        (metrics&&!r.query.isEmpty()&&r.query!=u"window=5m"&&r.query!=u"window=15m"))
        return ready(publicError(context,400,"SYSTEM_INFO_QUERY_INVALID",QStringLiteral("系统信息查询参数无效")));
    auto c=cookie(r,kSessionCookieName);
    if(c.state!=CookieState::Found||!canonicalToken(c.value)) {
        wipe(c.value);auto response=publicError(context,401,"AUTH_SESSION_INVALID",QStringLiteral("请先登录"));addClearedCookies(&response);return ready(response);
    }
    if(m_inFlight.fetch_add(1)>=8){--m_inFlight;wipe(c.value);return ready(unavailableResponse(context,true));}
    const auto lease=m_auth.authorizationLeaseProof();const auto stamp=lease->stamp();
    auto submission=m_auth.submit(identity::CurrentSessionRequest{QString::fromLatin1(c.value),{},false});wipe(c.value);
    if(!submission.accepted()){--m_inFlight;return ready(unavailableResponse(context,true));}
    return submission.result.then(QtFuture::Launch::Sync,[this,context,metrics,minutes=r.query==u"window=5m"?5:15,lease,stamp](identity::CurrentSessionResult result){
        struct Done{std::atomic_int &count;~Done(){--count;}}done{m_inFlight};
        if(result.outcome==identity::CurrentSessionOutcome::InvalidSession){auto response=publicError(context,401,"AUTH_SESSION_INVALID",QStringLiteral("登录已失效"));addClearedCookies(&response);return response;}
        const auto now=QDateTime::currentDateTimeUtc();const auto age=result.evaluatedAtUtc.msecsTo(now);
        if(!result.succeeded()||!result.evaluatedAtUtc.isValid()||age<0||age>2000||!lease->usable(stamp))return unavailableResponse(context,false);
        if(!canReadSystemInfo(*result.success,now))return publicError(context,403,"SYSTEM_INFO_ACCESS_DENIED",QStringLiteral("无权查看系统信息"));
        auto body=metrics?m_service.metrics(minutes):m_service.info();
        if (metrics && m_cleanupStatus) {
            const auto cleanup = m_cleanupStatus();
            if (!cleanup.isEmpty()) body.insert("historyCleanup",cleanup);
        }
        auto response=transport::HttpResponse::json(body);disableCaching(&response);
        if(!lease->usable(stamp))return unavailableResponse(context,false);
        return response;
    });
}
}
