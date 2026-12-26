#include "powercommscada/app/HttpPerformanceMonitor.h"
#include "powercommscada/transport/IHttpTransport.h"
#include <QMutexLocker>
#include <QRegularExpression>
#include <QUuid>
#include <algorithm>
namespace powercommscada::app {
namespace {
constexpr std::array<quint64,14> Bounds{1,5,10,25,50,100,250,500,1000,2500,5000,10000,30000,HttpPerformanceMonitor::MaximumDurationMs};
using Event=identity::audit::AuditEvent;
QString uuid(){return QUuid::createUuid().toString(QUuid::WithoutBraces);}
Event event(QString action,QString generation){
    Event e;e.actorId="scada-runtime";e.moduleId="performance";e.action=std::move(action);e.subjectType="audit";e.subjectId="http";
    e.occurredAtUtc=QDateTime::currentDateTimeUtc();e.context.sourceId=std::move(generation);e.outcome="success";return e;
}
bool eligible(QStringView route){return route.startsWith(u"/api/")&&route!=u"/api/v1/health";}
QString requestId(QString value){
    static const QRegularExpression id(QStringLiteral("\\A[a-fA-F0-9]{8}-[a-fA-F0-9]{4}-[a-fA-F0-9]{4}-[a-fA-F0-9]{4}-[a-fA-F0-9]{12}\\z"));
    return id.match(value).hasMatch()?value:uuid();
}
}
HttpPerformanceMonitor::HttpPerformanceMonitor(NetworkSampler network)
    :m_generation(uuid()),m_network(std::move(network)),m_startedAt(QDateTime::currentDateTimeUtc()){m_elapsed.start();}
void HttpPerformanceMonitor::networkStarted()
{
    if (!m_network) return;
    const auto initial = m_network();
    QMutexLocker lock(&m_mutex);
    m_listenerGeneration = uuid();
    m_lastNetwork = initial;
}
void HttpPerformanceMonitor::observe(QString method,QString route,QString id,int status,quint64 duration){
    static const QRegularExpression path(QStringLiteral("\\A/[A-Za-z0-9_.:/-]{0,127}\\z"));
    if(!eligible(route)||!path.match(route).hasMatch()||!QStringList{"GET","POST","PUT","PATCH","DELETE","HEAD","OPTIONS"}.contains(method))return;
    id=requestId(std::move(id));if(status<100||status>599)status=500;
    QMutexLocker lock(&m_mutex);
    if(m_count>=MaximumSamples){++m_excluded;return;}
    const bool capped=duration>MaximumDurationMs;
    if(capped){duration=MaximumDurationMs;++m_capped;}
    ++m_count;m_total+=duration;m_maximum=std::max(m_maximum,duration);
    m_errors+=status>=500;m_denied+=status==401||status==403;
    const auto bucket=std::lower_bound(Bounds.begin(),Bounds.end(),duration)-Bounds.begin();++m_histogram[size_t(bucket)];
    if(duration<1000)return;
    ++m_slow;
    if(m_retainedSlow>=MaximumSlowRecords){++m_suppressed;return;}
    ++m_retainedSlow;
    auto e=event("performance.http.slow",m_generation);e.context.requestId=std::move(id);e.context.reasonCode="HTTP_SLOW_REQUEST";
    e.outcome=status==401||status==403?"denied":status==409?"conflict":status>=400?"failed":"success";
    e.details={{"requestMethod",method},{"requestRoute",route},{"httpStatus",status},
        {"maxDurationMs",qint64(duration)},{"durationCappedCount",QString::number(capped?1:0)}};
    m_pending.push_back(std::move(e));
}
QVector<Event> HttpPerformanceMonitor::take(bool rotate){
    // The caller runs on the transport thread. Sampling never takes the
    // HTTP handler statistics lock across the network callback.
    auto snapshot = rotate && m_network ? m_network() : QJsonObject{};
    QMutexLocker lock(&m_mutex);QVector<Event> result=std::move(m_pending);m_pending.clear();
    const auto now=QDateTime::currentDateTimeUtc();
    if(rotate&&(m_count||m_excluded)){
        const auto upper=[&](quint64 percentile){const auto required=(m_count*percentile+99)/100;quint64 seen=0;
            for(size_t i=0;i<Bounds.size();++i){seen+=m_histogram[i];if(seen>=required)return Bounds[i];}return Bounds.back();};
        auto e=event("performance.http.window",m_generation);
        e.details={{"windowStartedAt",m_startedAt.toString(Qt::ISODateWithMs)},{"windowEndedAt",now.toString(Qt::ISODateWithMs)},
            {"windowDurationMs",qint64(std::clamp<qint64>(m_elapsed.elapsed(),0,qint64(MaximumDurationMs)))},
            {"requestCount",QString::number(m_count)},{"errorCount",QString::number(m_errors)},{"deniedCount",QString::number(m_denied)},
            {"slowCount",QString::number(m_slow)},{"suppressedCount",QString::number(m_suppressed)},
            {"durationCappedCount",QString::number(m_capped)},{"excludedCount",QString::number(m_excluded)},
            {"meanDurationMs",qint64(m_count?m_total/m_count:0)},{"maxDurationMs",qint64(m_maximum)},
            {"p50UpperMs",qint64(upper(50))},{"p95UpperMs",qint64(upper(95))},{"p99UpperMs",qint64(upper(99))}};
        result.push_back(std::move(e));
    }
    if (!snapshot.isEmpty() && !m_listenerGeneration.isEmpty() && snapshot != m_lastNetwork) {
        auto record = event("performance.network.window", m_listenerGeneration);
        record.subjectId = "web-network";
        record.details = snapshot;
        m_lastNetwork = std::move(snapshot);
        result.push_back(std::move(record));
    }
    if(rotate){m_count=m_total=m_maximum=m_errors=m_denied=m_slow=m_suppressed=m_capped=m_excluded=0;
        m_retainedSlow=0;m_histogram.fill(0);m_startedAt=now;m_elapsed.restart();}
    return result;
}
namespace {
class PerformanceTransport final:public transport::IHttpTransport {
public:
    PerformanceTransport(std::unique_ptr<IHttpTransport> wrapped,std::shared_ptr<HttpPerformanceMonitor> monitor)
        :m_wrapped(std::move(wrapped)),m_monitor(std::move(monitor)){}
    bool listen(const QString &address,quint16 port,QString *error) override{
        if (!m_wrapped->listen(address,port,error)) return false;
        m_monitor->networkStarted();
        return true;
    }
    void stop() override{m_wrapped->stop();}
    quint16 boundPort() const override{return m_wrapped->boundPort();}
    void addRoute(const QString &method,const QString &path,Handler handler) override{
        if(!eligible(path)){m_wrapped->addRoute(method,path,std::move(handler));return;}
        m_wrapped->addRoute(method,path,[monitor=m_monitor,method,path,handler=std::move(handler)](const auto &request){
            QElapsedTimer timer;timer.start();
            try{auto response=handler(request);monitor->observe(method,path,request.requestId,response.status,quint64(timer.elapsed()));return response;}
            catch(...){monitor->observe(method,path,request.requestId,500,quint64(timer.elapsed()));throw;}
        });
    }
    void addAsyncRoute(const QString &method,const QString &path,AsyncHandler handler) override{
        if(!eligible(path)){m_wrapped->addAsyncRoute(method,path,std::move(handler));return;}
        m_wrapped->addAsyncRoute(method,path,[monitor=m_monitor,method,path,handler=std::move(handler)](const auto &request){
            QElapsedTimer timer;timer.start();const auto id=requestId(request.requestId);
            auto observe=[monitor,method,path,id,timer](int status){monitor->observe(method,path,id,status,quint64(timer.elapsed()));};
            try{
                return handler(request).then(QtFuture::Launch::Sync,[observe](transport::HttpResponse response){observe(response.status);return response;})
                    .onFailed([observe,id,path]{observe(503);auto response=transport::HttpResponse::json(
                        transport::makeErrorPayload("SERVICE_UNAVAILABLE","服务暂不可用",id,path),503);
                        response.headers.push_back({"Cache-Control","no-store"});return response;})
                    .onCanceled([observe,id,path]{observe(503);auto response=transport::HttpResponse::json(
                        transport::makeErrorPayload("SERVICE_UNAVAILABLE","服务暂不可用",id,path),503);
                        response.headers.push_back({"Cache-Control","no-store"});return response;});
            }catch(...){observe(500);throw;}
        });
    }
    void addWebSocketRoute(const QString &path,WebSocketGuard guard,WebSocketHandler handler) override{
        m_wrapped->addWebSocketRoute(path,std::move(guard),std::move(handler));
    }
private:
    std::unique_ptr<IHttpTransport> m_wrapped;std::shared_ptr<HttpPerformanceMonitor> m_monitor;
};
}
std::unique_ptr<transport::IHttpTransport> observeHttpPerformance(std::unique_ptr<transport::IHttpTransport> transport,std::shared_ptr<HttpPerformanceMonitor> monitor){
    return std::make_unique<PerformanceTransport>(std::move(transport),std::move(monitor));
}
}
