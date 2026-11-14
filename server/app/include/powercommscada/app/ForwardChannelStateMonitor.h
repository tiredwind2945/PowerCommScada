#pragma once
#include <powercomm/forwardwire/ChannelState.h>
#include <QElapsedTimer>
#include <QHash>
#include <QMutex>
#include <QMutexLocker>
#include <functional>

namespace powercommscada::app {
// Current display evidence only. Registered nodes bound allocation; no SQL or
// callbacks into a socket from HTTP worker threads. Expiry uses a monotonic clock.
class ForwardChannelStateMonitor {
public:
    static constexpr qsizetype MaximumEntries=65536;
    static constexpr qsizetype MaximumEncodedBytes=64*1024*1024;
    struct Stats { qsizetype entries=0,encodedBytes=0;quint64 droppedBatches=0,probeTimeouts=0; };
    explicit ForwardChannelStateMonitor(std::function<qint64()> clock={},qsizetype capacity=MaximumEntries)
        :m_clock(std::move(clock)),m_capacity(qBound<qsizetype>(0,capacity,MaximumEntries)){m_elapsed.start();}
    static QJsonObject unknown() {
        return {{"schemaVersion",1},{"validForMillis",0},{"status","unknown"},{"reason","not_observed"},
            {"evidence",QJsonValue(QJsonValue::Null)},{"receivedTime",QJsonValue(QJsonValue::Null)}};
    }
    bool reset(const QSet<QString> &nodes={}) {
        QMutexLocker lock(&m_mutex);m_nodes.clear();m_stats={};
        if(nodes.size()>4096)return false;
        for(const auto &id:nodes){if(!PowerComm::ForwardWire::identifier(id)){m_nodes.clear();return false;}m_nodes.insert(id,{});}
        return true;
    }
    bool begin(const QString &node,quint64 epoch) {
        QMutexLocker lock(&m_mutex);auto it=m_nodes.find(node);
        if(it==m_nodes.end()||!epoch||epoch<=it->epoch)return false;
        clear(*it);it->epoch=epoch;it->active=true;it->reason.clear();return true;
    }
    void invalidate(const QString &node,quint64 epoch,bool configuration=false) {
        QMutexLocker lock(&m_mutex);auto it=m_nodes.find(node);
        if(it==m_nodes.end()||it->epoch!=epoch)return;
        it->active=false;it->reason=configuration?QStringLiteral("configuration_changed"):QStringLiteral("session_unavailable");
    }
    void probeExpired(){QMutexLocker lock(&m_mutex);++m_stats.probeTimeouts;}
    bool accept(const QJsonObject &batch,quint32 roundTripMillis=0) {
        using namespace PowerComm::ForwardWire;
        if(!validChannelStateBatch(batch)||roundTripMillis>=ChannelStateRequestMillis)return false;
        QMutexLocker lock(&m_mutex);auto node=m_nodes.find(batch["nodeId"].toString());
        if(node==m_nodes.end()||!node->active||node->epoch!=batch["sessionEpoch"].toString().toULongLong())return false;
        const auto project=batch["projectId"].toString(),revision=batch["configRevision"].toString();
        const auto sequence=batch["sequence"].toString().toULongLong();
        if(sequence<=node->sequences.value(project))return false;
        QHash<QString,Entry> next;qsizetype addedBytes=0,removedBytes=0,removedCount=0;
        // Optional diagnostics belong to the independent log pipeline. Keep
        // the existing display/alarm cache budget and public runtime shape.
        auto runtime=batch.value("runtimeStatistics");
        if(hasNetworkDiagnostics(runtime)){
            auto rows=runtime.toArray();for(qsizetype i=0;i<rows.size();++i){auto row=rows[i].toObject();row.remove("network");rows[i]=row;}runtime=rows;
        }
        const auto now=tick();const auto received=instant(QDateTime::currentDateTimeUtc());
        for(const auto &v:batch["channels"].toArray()) {
            const auto row=v.toObject();const auto key=project+u'/' +row["channelId"].toString();
            const auto old=node->entries.constFind(key);const auto generation=row["generation"].toString().toULongLong();
            if(old!=node->entries.cend()&&old->evidence["configRevision"]==QJsonValue(revision)&&generation&&generation<old->generation)return false;
            const auto evidence=channelEvidence(batch,row);const auto telemetry=next.isEmpty()?runtime:QJsonValue();
            const auto bytes=QJsonDocument(evidence).toJson(QJsonDocument::Compact).size()+128+(telemetry.isArray()?QJsonDocument(telemetry.toArray()).toJson(QJsonDocument::Compact).size():0);
            next.insert(key,{evidence,received,now-qint64(roundTripMillis),bytes,generation?generation:old!=node->entries.cend()?old->generation:0,telemetry});addedBytes+=bytes;
        }
        for(auto it=node->entries.cbegin();it!=node->entries.cend();++it)
            if(it->evidence["projectId"]==QJsonValue(project)){removedBytes+=it->bytes;++removedCount;}
        if(m_stats.entries-removedCount+next.size()>m_capacity||m_stats.encodedBytes-removedBytes+addedBytes>MaximumEncodedBytes
            ||node->entries.size()-removedCount+next.size()>MaximumChannelStates) {
            clear(*node);++m_stats.droppedBatches;return false;
        }
        for(auto it=node->entries.begin();it!=node->entries.end();)
            if(it->evidence["projectId"]==QJsonValue(project))it=node->entries.erase(it);else ++it;
        for(auto it=next.cbegin();it!=next.cend();++it)node->entries.insert(it.key(),it.value());
        node->sequences[project]=sequence;m_stats.entries+=next.size()-removedCount;m_stats.encodedBytes+=addedBytes-removedBytes;return true;
    }
    QJsonObject read(QStringView nodeId,QStringView project,QStringView revision,QStringView channel) const {
        QMutexLocker lock(&m_mutex);const auto node=m_nodes.constFind(nodeId.toString());if(node==m_nodes.cend())return unknown();
        const auto it=node->entries.constFind(project.toString()+u'/' +channel.toString());
        if(it==node->entries.cend()||it->evidence["configRevision"]!=QJsonValue(revision.toString()))return unknown();
        const auto elapsed=tick()-it->tick;
        const auto reason=!node->active?node->reason:elapsed<0||elapsed>=PowerComm::ForwardWire::ChannelStateValidityMillis?QStringLiteral("expired"):QString{};
        return {{"schemaVersion",1},{"status",reason.isEmpty()?"current":"stale"},{"reason",reason},
            {"evidence",it->evidence},{"receivedTime",it->received},{"validForMillis",reason.isEmpty()?int(PowerComm::ForwardWire::ChannelStateValidityMillis-elapsed):0}};
    }
    QJsonObject runtime(QStringView nodeId,QStringView project,QStringView revision) const {
        QMutexLocker lock(&m_mutex); const auto node=m_nodes.constFind(nodeId.toString());
        auto result=unknown(); result["runtimeStatistics"]=QJsonArray{};
        if(node==m_nodes.cend())return result;
        for(const auto &entry:node->entries) {
            if(!entry.telemetry.isArray()||entry.evidence["projectId"]!=QJsonValue(project.toString())||entry.evidence["configRevision"]!=QJsonValue(revision.toString()))continue;
            const auto elapsed=tick()-entry.tick;
            const auto reason=!node->active?node->reason:elapsed<0||elapsed>=PowerComm::ForwardWire::ChannelStateValidityMillis?QStringLiteral("expired"):QString{};
            result["status"]=reason.isEmpty()?"current":"stale";result["reason"]=reason;
            result["validForMillis"]=reason.isEmpty()?int(PowerComm::ForwardWire::ChannelStateValidityMillis-elapsed):0;
            auto scope=entry.evidence;scope.remove("channel");result["evidence"]=scope;
            result["receivedTime"]=entry.received;result["runtimeStatistics"]=entry.telemetry;return result;
        }
        return result;
    }
    Stats stats()const{QMutexLocker lock(&m_mutex);return m_stats;}
private:
    struct Entry {QJsonObject evidence,received;qint64 tick=0;qsizetype bytes=0;quint64 generation=0;QJsonValue telemetry;};
    struct Node {quint64 epoch=0;bool active=false;QString reason;QHash<QString,Entry> entries;QHash<QString,quint64> sequences;};
    void clear(Node &node){for(const auto &e:node.entries){--m_stats.entries;m_stats.encodedBytes-=e.bytes;}node.entries.clear();node.sequences.clear();}
    qint64 tick()const{return m_clock?m_clock():m_elapsed.elapsed();}
    mutable QMutex m_mutex;QHash<QString,Node> m_nodes;Stats m_stats;
    QElapsedTimer m_elapsed;std::function<qint64()> m_clock;qsizetype m_capacity;
};
}
