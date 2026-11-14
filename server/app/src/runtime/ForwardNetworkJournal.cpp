#include "powercommscada/app/ForwardNetworkJournal.h"
#include <powercomm/forwardwire/ChannelState.h>
#include <QJsonArray>
#include <limits>
namespace powercommscada::app {
namespace {
using Event=identity::audit::AuditEvent;
void increment(quint64 &n){if(n!=std::numeric_limits<quint64>::max())++n;}
QMap<QString,quint64> counters(const QJsonObject &row){
    QMap<QString,quint64> out;
    for(const auto key:{"receivedPoints","submittedRequests","completedRequests","failedRequests"})
        if(row.contains(key))out[key]=row[key].toString().toULongLong();
    const auto n=row["network"].toObject();
    for(const auto key:{"receivedBytes","sentBytes","reconnectCount","timedOutRequests","cancelledRequests","droppedRequests"})
        if(n.contains(key))out[key]=n[key].toString().toULongLong();
    if(n.contains("errorCount"))out["protocolErrorCount"]=n["errorCount"].toString().toULongLong();
    const auto udp=row["udp"].toObject();
    if(!udp.isEmpty()){out["udpSentDatagrams"]=udp["sentDatagrams"].toString().toULongLong();out["udpRejectedRequests"]=udp["rejectedRequests"].toString().toULongLong();}
    return out;
}
bool decreased(const QMap<QString,quint64> &now,const QMap<QString,quint64> &old){
    if(now.keys()!=old.keys())return true;
    for(auto it=now.begin();it!=now.end();++it)if(it.value()<old.value(it.key()))return true;
    return false;
}
QString coverage(const QJsonObject &row){return row.contains("network")?QStringLiteral("network"):row.contains("receivedPoints")?QStringLiteral("runtime"):QStringLiteral("state");}
bool problem(const QJsonObject &row){const auto state=row["state"].toString();return state==u"error"||state==u"disconnected"||state==u"unavailable";}
bool failedDelta(const QMap<QString,quint64> &now,const QMap<QString,quint64> &old){
    for(const auto key:{"failedRequests","timedOutRequests","droppedRequests","protocolErrorCount","udpRejectedRequests","reconnectCount"})
        if(now.contains(key)&&now.value(key)>old.value(key))return true;
    return false;
}
}
QString ForwardNetworkObservations::Stats::description()const{
    return QStringLiteral("scopes=%1; channels=%2; batches=%3; invalid=%4; capacityRejected=%5; recordRejected=%6; gapRecords=%7; expired=%8")
        .arg(scopes).arg(channels).arg(batches).arg(invalid).arg(capacityRejected).arg(recordRejected).arg(gapRecords).arg(expired);
}
ForwardNetworkObservations::ForwardNetworkObservations(identity::audit::AuditEventRecorder recorder,std::function<qint64()> clock,QString generation)
    :m_recorder(std::move(recorder)),m_clock(std::move(clock)),m_generation(generation.isEmpty()?QUuid::createUuid().toString(QUuid::WithoutBraces):std::move(generation)){m_elapsed.start();}
qint64 ForwardNetworkObservations::tick()const{return m_clock?m_clock():m_elapsed.elapsed();}
ForwardNetworkObservations::Stats ForwardNetworkObservations::stats()const{QMutexLocker lock(&m_mutex);return m_stats;}
Event ForwardNetworkObservations::event(const Scope &scope,const Entry &entry,QString action,QString phase,QString previous,bool delta,qint64 duration)const{
    const auto &b=scope.envelope;const auto &r=entry.row;Event e;
    e.projectId=b["projectId"].toString();e.actorId="scada-runtime";e.moduleId="integration.forward.network";
    e.action=std::move(action);e.subjectType="channel";e.subjectId=r["channelId"].toString();e.outcome="success";e.occurredAtUtc=QDateTime::currentDateTimeUtc();
    e.context.sourceId=m_generation;e.context.configRevision=b["configRevision"].toString();e.context.requestId=b["requestId"].toString();e.context.reasonCode=phase;
    const auto source=b["sampledTime"].toObject();
    e.details={{"nodeId",b["nodeId"]},{"forwardInstanceId",b["instanceId"]},{"phase",phase},{"toState",r["state"]},{"channelGeneration",r["generation"]},
        {"sessionEpoch",b["sessionEpoch"]},{"sampleSequence",b["sequence"]},{"sampledSeconds",source["seconds"]},{"sampledNanos",source["nanos"]},
        {"observationCoverage","sampled"},{"telemetryCoverage",coverage(r)},{"counterBasis",delta?"delta":entry.counters.isEmpty()?"none":"cumulative"}};
    if(!previous.isEmpty())e.details["fromState"]=previous;
    const auto n=r["network"].toObject();
    if(!n.isEmpty()){e.details["protocol"]=n["protocol"];e.details["channelRole"]=n["role"];e.details["lastErrorCode"]=n["lastErrorCode"];e.details["inFlight"]=n["inFlightRequests"];}
    if(r.contains("queuedRequests")&&r["queuedRequests"].toInt()>-1&&r["queuedRequests"].toInt()<=1000000)e.details["queueDepth"]=r["queuedRequests"];
    for(auto it=entry.counters.begin();it!=entry.counters.end();++it)e.details[it.key()]=QString::number(delta?it.value()-entry.baseline.value(it.key()):it.value());
    if(delta)e.details["windowDurationMs"]=int(qMin(duration,qint64(86400000)));
    return e;
}
bool ForwardNetworkObservations::record(Scope &scope,Event e){
    if(m_recorder&&m_recorder(std::move(e)))return true;
    increment(m_stats.recordRejected);increment(scope.lost);return false;
}
void ForwardNetworkObservations::gap(Scope &scope){
    if(!scope.lost||scope.entries.isEmpty())return;
    auto e=event(scope,scope.entries.cbegin().value(),"network.observation.gap","log_admission_rejected");
    e.details={{"nodeId",scope.envelope["nodeId"]},{"forwardInstanceId",scope.envelope["instanceId"]},{"sessionEpoch",scope.envelope["sessionEpoch"]},
        {"sampleSequence",scope.envelope["sequence"]},{"observationCoverage","sampled"},{"lostRecords",QString::number(scope.lost)},{"phase","log_admission_rejected"}};
    if(m_recorder&&m_recorder(std::move(e))){scope.lost=0;increment(m_stats.gapRecords);}
}
void ForwardNetworkObservations::flushPartial(Scope &scope,Entry &entry){
    const auto elapsed=entry.receivedTick-entry.windowStart;if(elapsed<=0||entry.counters.isEmpty())return;
    record(scope,event(scope,entry,(problem(entry.row)||failedDelta(entry.counters,entry.baseline))?"network.channel.window.warning":"network.channel.window",
        "sample_window_partial",{},true,elapsed));
    entry.windowStart=entry.receivedTick;entry.baseline=entry.counters;
}
bool ForwardNetworkObservations::observe(const QJsonObject &batch,quint32 roundTrip){
    using namespace PowerComm::ForwardWire;QMutexLocker lock(&m_mutex);
    if(!validChannelStateBatch(batch)||roundTrip>=ChannelStateRequestMillis){increment(m_stats.invalid);return false;}
    const auto key=batch["nodeId"].toString()+'/'+batch["projectId"].toString();const auto epoch=batch["sessionEpoch"].toString().toULongLong(),sequence=batch["sequence"].toString().toULongLong();
    auto found=m_scopes.find(key);const bool exists=found!=m_scopes.end();
    if(exists&&(epoch<found->epoch||(epoch==found->epoch&&sequence<=found->sequence))){increment(m_stats.invalid);return false;}
    QHash<QString,QJsonObject> rows;
    for(const auto &v:batch["channels"].toArray()){const auto r=v.toObject();rows[r["channelId"].toString()]=r;}
    for(const auto &v:batch["runtimeStatistics"].toArray()){const auto r=v.toObject();const auto id=r["channelId"].toString();
        // The same input channel must agree with the trusted state sample.
        if(rows.contains(id)&&(rows[id]["generation"]!=r["generation"]||rows[id]["state"]!=r["state"])){increment(m_stats.invalid);return false;}
        rows[id]=r;
    }
    if((!exists&&m_scopes.size()>=MaximumScopes)||m_stats.channels-(exists?found->entries.size():0)+rows.size()>MaximumChannels){increment(m_stats.capacityRejected);return false;}
    const auto now=tick();
    const bool sameContext=exists&&found->epoch==epoch&&found->envelope["instanceId"]==batch["instanceId"]&&found->envelope["configRevision"]==batch["configRevision"];
    if(sameContext)for(auto it=rows.begin();it!=rows.end();++it){const auto gen=it.value()["generation"].toString().toULongLong();
        if(gen&&found->entries.contains(it.key())&&gen<found->entries[it.key()].maximumGeneration){increment(m_stats.invalid);return false;}}
    if(!exists){found=m_scopes.insert(key,Scope{});m_stats.scopes=m_scopes.size();}
    auto &scope=found.value();gap(scope);
    const bool contextChanged=scope.epoch!=epoch||scope.envelope["instanceId"]!=batch["instanceId"]||scope.envelope["configRevision"]!=batch["configRevision"];
    const auto oldEnvelope=scope.envelope;
    auto old=std::move(scope.entries);scope.entries.clear();scope.envelope=batch;scope.envelope.remove("channels");scope.envelope.remove("runtimeStatistics");scope.epoch=epoch;scope.sequence=sequence;
    bool admitted=true;
    for(auto it=rows.begin();it!=rows.end();++it){
        Entry next;next.row=it.value();next.counters=counters(next.row);next.tick=now-qint64(roundTrip);next.receivedTick=now;next.windowStart=now;next.baseline=next.counters;
        const auto prior=old.constFind(it.key());const bool continuous=!contextChanged&&prior!=old.cend()&&prior->current&&now>=prior->tick&&now-prior->tick<ChannelStateValidityMillis
            &&prior->row["generation"]==next.row["generation"]&&coverage(prior->row)==coverage(next.row);
        next.maximumGeneration=next.row["generation"].toString().toULongLong();
        if(!contextChanged&&prior!=old.cend())next.maximumGeneration=qMax(next.maximumGeneration,prior->maximumGeneration);
        const bool reset=continuous&&decreased(next.counters,prior->counters);
        if(!continuous||reset){
            const auto action=reset?QStringLiteral("network.channel.counter_reset"):problem(next.row)?QStringLiteral("network.channel.problem"):QStringLiteral("network.channel.observed");
            admitted=record(scope,event(scope,next,action,reset?"counter_reset":"sample_baseline"))&&admitted;
        }else{
            next.baseline=prior->baseline;next.windowStart=prior->windowStart;
            const bool stateChanged=prior->row["state"]!=next.row["state"];
            const bool errorChanged=prior->row["network"].toObject()["lastErrorCode"]!=next.row["network"].toObject()["lastErrorCode"];
            const bool errorReported=errorChanged&&next.row["network"].toObject()["lastErrorCode"]!=QJsonValue("none");
            if(stateChanged||errorChanged)admitted=record(scope,event(scope,next,(problem(next.row)||errorReported)?"network.channel.problem":"network.channel.observed","sample_change",prior->row["state"].toString()))&&admitted;
            if(!next.counters.isEmpty()&&now-next.windowStart>=WindowMillis){
                admitted=record(scope,event(scope,next,(problem(next.row)||failedDelta(next.counters,next.baseline))?"network.channel.window.warning":"network.channel.window","sample_window",{},true,now-next.windowStart))&&admitted;
                next.windowStart=now;next.baseline=next.counters;
            }
        }
        scope.entries.insert(it.key(),std::move(next));
    }
    for(auto it=old.begin();it!=old.end();++it)if(!scope.entries.contains(it.key())&&it->current){
        Scope prior;prior.envelope=oldEnvelope;
        auto e=event(prior,it.value(),"network.channel.unavailable","sample_omitted");
        e.details["fromState"]=it->row["state"];e.details["toState"]="unknown";e.details["counterBasis"]="none";e.details.remove("queueDepth");e.details.remove("inFlight");
        for(auto counter=it->counters.begin();counter!=it->counters.end();++counter)e.details.remove(counter.key());
        admitted=record(scope,std::move(e))&&admitted;
    }
    m_stats.channels+=scope.entries.size()-old.size();increment(m_stats.batches);return admitted;
}
void ForwardNetworkObservations::invalidate(QStringView node,quint64 epoch,QStringView reason){
    QMutexLocker lock(&m_mutex);
    for(auto &scope:m_scopes){
        if(scope.envelope["nodeId"]!=QJsonValue(node.toString())||scope.epoch!=epoch)continue;
        gap(scope);for(auto &entry:scope.entries)if(entry.current){entry.current=false;
            flushPartial(scope,entry);
            auto e=event(scope,entry,"network.channel.unavailable",reason==u"configuration_changed"?"configuration_unverified":"session_unavailable");e.details["counterBasis"]="none";e.details.remove("queueDepth");e.details.remove("inFlight");
            e.details["fromState"]=entry.row["state"];e.details["toState"]="unknown";
            for(auto it=entry.counters.begin();it!=entry.counters.end();++it)e.details.remove(it.key());
            record(scope,std::move(e));}
    }
}
void ForwardNetworkObservations::expire(){
    using namespace PowerComm::ForwardWire;QMutexLocker lock(&m_mutex);const auto now=tick();
    for(auto &scope:m_scopes){gap(scope);for(auto &entry:scope.entries)if(entry.current&&(now<entry.tick||now-entry.tick>=ChannelStateValidityMillis)){
        entry.current=false;flushPartial(scope,entry);auto e=event(scope,entry,"network.channel.unavailable","sample_expired");e.details["counterBasis"]="none";e.details.remove("queueDepth");e.details.remove("inFlight");
        e.details["fromState"]=entry.row["state"];e.details["toState"]="unknown";
        for(auto it=entry.counters.begin();it!=entry.counters.end();++it)e.details.remove(it.key());
        record(scope,std::move(e));increment(m_stats.expired);
    }}
}
std::unique_ptr<AuditJournal> createForwardNetworkJournal(AppConfig::IdentitySettings settings,
    std::shared_ptr<const ISecretProvider> secrets,AppConfig::AuditJournalSettings spool){
    if(!spool.directory.isEmpty())return std::make_unique<AuditJournal>(createMySqlReliableAuditSinkFactory(std::move(settings),std::move(secrets)),
        AuditSpool::Options{spool.directory+"/network",spool.instanceId,"network",spool.maximumBytes},"integration.forward.network","network.journal");
    return std::make_unique<AuditJournal>(createMySqlAuditSinkFactory(std::move(settings),std::move(secrets)),"integration.forward.network","network.journal");
}
}
