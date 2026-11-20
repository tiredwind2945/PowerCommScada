#include "powercommscada/statistics/StatisticsLedger.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <limits>

namespace powercommscada::statistics {
namespace {
bool fail(QString *e,const char *s){if(e)*e=QString::fromLatin1(s);return false;}
QJsonObject dataJson(const SignalLedger &data){QJsonArray intervals,edges;for(const auto &s:data.intervals)intervals.append(intervalJson(s));
    for(const auto &e:data.edges)edges.append(QJsonObject{{"utcNanos",QString::number(e.utcNanos)},{"active",e.active},{"sequence",QString::number(e.sequence)}});
    return {{"equipmentId",data.equipmentId},{"role",data.role},{"intervals",intervals},{"edges",edges}};
}
QByteArray hash(const QJsonObject &o){return QCryptographicHash::hash(QJsonDocument(o).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256);}
bool validate(const SignalLedger &data,QString *error){
    if(data.intervals.size()>StatisticsLedger::MaximumIntervals||data.edges.size()>StatisticsLedger::MaximumEdges)return fail(error,"STATISTICS_LEDGER_BUDGET");
    if(data.intervals.isEmpty()) {
        if(data.edges.isEmpty())return true;
        Totals ignored;
        return aggregate({},data.edges,0,std::numeric_limits<qint64>::max(),&ignored,error);
    }
    for(qsizetype i=1;i<data.intervals.size();++i)if(data.intervals[i-1].throughNanos!=data.intervals[i].fromNanos)return fail(error,"STATISTICS_LEDGER_COVERAGE_GAP");
    Totals totals;if(!aggregate(data.intervals,data.edges,data.intervals.first().fromNanos,data.intervals.last().throughNanos,&totals,error))return false;
    for(const auto &edge:data.edges)if(edge.utcNanos<data.intervals.first().fromNanos||edge.utcNanos>data.intervals.last().throughNanos)return fail(error,"STATISTICS_LEDGER_EDGE_OUTSIDE");
    return true;
}
void appendSpan(QVector<Interval> &rows,const Interval &span){
    if(!rows.isEmpty()){auto &last=rows.last();if(last.throughNanos==span.fromNanos&&last.state==span.state&&last.reason==span.reason
        &&last.durationNanos==quint64(last.throughNanos-last.fromNanos)&&span.durationNanos==quint64(span.throughNanos-span.fromNanos)){
        last.throughNanos=span.throughNanos;last.durationNanos+=span.durationNanos;last.throughSequence=span.throughSequence;return;}}
    rows.append(span);
}
}
bool StatisticsLedger::append(const SignalChange &change,QString *error){
    if(!equipment::isEquipmentIdentifier(change.equipmentId)||(change.role!=u"running"&&change.role!=u"fault"))return fail(error,"STATISTICS_LEDGER_IDENTITY");
    if(!m_data.equipmentId.isEmpty()&&(m_data.equipmentId!=change.equipmentId||m_data.role!=change.role))return fail(error,"STATISTICS_LEDGER_IDENTITY");
    if(change.step.replayed)return true;
    auto next=m_data;next.equipmentId=change.equipmentId;next.role=change.role;
    for(const auto &span:change.step.intervals)appendSpan(next.intervals,span);
    next.edges+=change.step.edges;
    if(!validate(next,error))return false;
    m_data=std::move(next);return true;
}
bool StatisticsLedger::query(qint64 from,qint64 through,Totals *out,QString *error)const{return aggregate(m_data.intervals,m_data.edges,from,through,out,error);}
QByteArray StatisticsLedger::sha256()const{return hash(dataJson(m_data));}
bool StatisticsLedger::replaceUnknownSuffix(qint64 from,const QVector<Interval> &intervals,const QVector<Edge> &edges,
    QByteArray expected,QByteArray installation,QString *error){
    if(m_data.intervals.isEmpty())return fail(error,"STATISTICS_INSTALLATION_INVALID");
    return replaceUnknownRange(from,m_data.intervals.last().throughNanos,intervals,edges,std::move(expected),std::move(installation),error);
}
bool StatisticsLedger::replaceUnknownRange(qint64 from,qint64 through,const QVector<Interval> &intervals,const QVector<Edge> &edges,
    QByteArray expected,QByteArray installation,QString *error){
    if(expected.size()!=32||installation.size()!=32||m_data.intervals.isEmpty()||intervals.isEmpty()||from<0||through<=from)
        return fail(error,"STATISTICS_INSTALLATION_INVALID");
    SignalLedger replacement{m_data.equipmentId,m_data.role,intervals,edges};
    const auto content=hash({{"from",QString::number(from)},{"through",QString::number(through)},{"replacement",dataJson(replacement)}});
    if(installation==m_lastInstallation)return content==m_lastInstallationContent||fail(error,"STATISTICS_INSTALLATION_CONFLICT");
    if(expected!=sha256())return fail(error,"STATISTICS_INSTALLATION_STALE");
    if(intervals.first().fromNanos!=from||intervals.last().throughNanos!=through||!validate(replacement,error)
        ||from<m_data.intervals.first().fromNanos||through>m_data.intervals.last().throughNanos)
        return fail(error,"STATISTICS_INSTALLATION_COVERAGE");
    for(const auto &edge:edges)if(edge.utcNanos>=through)return fail(error,"STATISTICS_INSTALLATION_EDGE_BOUNDARY");
    auto next=m_data;QVector<Interval> prefix,suffix;bool found=false;
    for(const auto &span:m_data.intervals){
        if(span.throughNanos<=from){prefix.append(span);continue;}
        if(span.fromNanos>=through){suffix.append(span);continue;}
        if(span.state!=State::Unknown)return fail(error,"STATISTICS_INSTALLATION_KNOWN_OVERWRITE");
        found=true;
        if((span.fromNanos<from||span.throughNanos>through)&&span.durationNanos!=quint64(span.throughNanos-span.fromNanos))
            return fail(error,"STATISTICS_INSTALLATION_CLOCK_MAPPING");
        if(span.fromNanos<from){auto keep=span;keep.throughNanos=from;keep.durationNanos=quint64(from-span.fromNanos);prefix.append(keep);}
        if(span.throughNanos>through){auto keep=span;keep.fromNanos=through;keep.durationNanos=quint64(span.throughNanos-through);suffix.append(keep);}
    }
    if(!found)return fail(error,"STATISTICS_INSTALLATION_RANGE");
    for(const auto &span:intervals)appendSpan(prefix,span);
    for(const auto &span:suffix)appendSpan(prefix,span);
    next.intervals=std::move(prefix);next.edges.clear();
    for(const auto &edge:m_data.edges)if(edge.utcNanos<from)next.edges.append(edge);
    next.edges+=edges;
    for(const auto &edge:m_data.edges)if(edge.utcNanos>=through)next.edges.append(edge);
    if(!validate(next,error))return false;
    m_data=std::move(next);m_lastInstallation=std::move(installation);m_lastInstallationContent=content;return true;
}
} // namespace powercommscada::statistics
