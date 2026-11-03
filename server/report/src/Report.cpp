#include "powercommscada/report/Report.h"
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include "Integer.h"
#include <map>
#include <optional>
namespace powercommscada::report {
using cpp_int=Integer;
namespace {
cpp_int pow10(int n){cpp_int r=1;while(n-->0)r*=10;return r;}
struct Number {cpp_int coefficient=0;int scale=0;};
std::optional<Number> number(QJsonObject v){
 const auto k=v["kind"].toString();QString s;
 if(k=="int64"||k=="uint64")s=v["value"].toString();
 else if(k=="decimal")return Number{cpp_int(v["coefficient"].toString().toStdString()),v["scale"].toInt()};
 else if(k=="float64")s=QString::number(v["value"].toDouble(),'g',17);else return {};
 int exponent=0;auto parts=s.toLower().split('e');s=parts[0];if(parts.size()==2)exponent=parts[1].toInt();
 int scale=0;const auto dot=s.indexOf('.');if(dot>=0){scale=s.size()-dot-1;s.remove(dot,1);}bool neg=s.startsWith('-');if(neg)s.remove(0,1);while(s.size()>1&&s.startsWith('0'))s.remove(0,1);
 Number n{cpp_int(s.toStdString()),scale-exponent};if(neg)n.coefficient=-n.coefficient;if(n.scale<0){n.coefficient*=pow10(-n.scale);n.scale=0;}return n;
}
int compare(const Number &a,const Number &b){auto s=std::max(a.scale,b.scale);cpp_int x=a.coefficient*pow10(s-a.scale),y=b.coefficient*pow10(s-b.scale);return x<y?-1:x>y?1:0;}
void add(Number &a,const Number &b){auto s=std::max(a.scale,b.scale);a.coefficient=a.coefficient*pow10(s-a.scale)+b.coefficient*pow10(s-b.scale);a.scale=s;}
QString decimal(cpp_int c,int scale){bool neg=c<0;if(neg)c=-c;QString s=QString::fromStdString(c.string());if(scale){s=s.rightJustified(scale+1,'0');s.insert(s.size()-scale,'.');while(s.endsWith('0'))s.chop(1);if(s.endsWith('.'))s.chop(1);}return neg&&s!="0"?"-"+s:s;}
QString mean(const Number &sum,int count){if(!count)return {};cpp_int numerator=sum.coefficient*pow10(18),denominator=pow10(sum.scale)*count;cpp_int q=numerator/denominator,r=numerator%denominator;if(r<0)r=-r;if(r*2>=denominator)q+=numerator<0?-1:1;return decimal(q,18);}
bool id(const QString &s){static QRegularExpression r("\\A[A-Za-z0-9][A-Za-z0-9_.:-]{0,63}\\z");return r.match(s).hasMatch();}
}
qint64 midnight(QDate d){return QDateTime(d,QTime(0,0),Qt::UTC).toSecsSinceEpoch()-8*3600;}
QString localTime(qint64 s,quint32 nanos){auto text=QDateTime::fromSecsSinceEpoch(s+8*3600,Qt::UTC).toString("yyyy-MM-dd HH:mm:ss");return nanos?text+QString(".%1").arg(nanos,9,10,QChar('0')):text;}
bool parseRequest(const QJsonObject &o,Request *out,QString *error){
 auto fail=[&]{if(error)*error=QStringLiteral("报表参数无效：1～100点、1～31天、取值容差1～60分钟");return false;};
 const QSet<QString> keys{"schemaVersion","action","projectId","operationId","kind","fromDate","throughDate","pointIds","toleranceMinutes"};for(auto it=o.begin();it!=o.end();++it)if(!keys.contains(it.key()))return fail();
 Request r;r.projectId=o["projectId"].toString();r.operationId=o["operationId"].toString();r.kind=o["kind"].toString();r.fromDate=QDate::fromString(o["fromDate"].toString(),Qt::ISODate);r.throughDate=QDate::fromString(o["throughDate"].toString(),Qt::ISODate);r.toleranceMinutes=o["toleranceMinutes"].toInt(5);
 if(!out||o["schemaVersion"]!=1||!id(r.projectId)||!id(r.operationId)||!QSet<QString>{"hourly","statistics","alarms","soe"}.contains(r.kind)||!r.fromDate.isValid()||!r.throughDate.isValid()||r.fromDate.year()<1970||r.throughDate.year()>9999||r.fromDate.daysTo(r.throughDate)<0||r.fromDate.daysTo(r.throughDate)>30||r.toleranceMinutes<1||r.toleranceMinutes>60||(o.contains("toleranceMinutes")&&o["toleranceMinutes"]!=r.toleranceMinutes)||!o["pointIds"].isArray())return fail();
 for(auto v:o["pointIds"].toArray()){auto p=v.toString();if(!id(p)||r.pointIds.contains(p))return fail();r.pointIds.append(p);}if(r.pointIds.isEmpty()||r.pointIds.size()>MaximumPoints)return fail();*out=r;return true;
}
QJsonObject requestJson(const Request &r){return {{"schemaVersion",1},{"projectId",r.projectId},{"operationId",r.operationId},{"kind",r.kind},{"fromDate",r.fromDate.toString(Qt::ISODate)},{"throughDate",r.throughDate.toString(Qt::ISODate)},{"pointIds",QJsonArray::fromStringList(r.pointIds)},{"toleranceMinutes",r.toleranceMinutes}};}
QString valueText(const QJsonValue &v){if(v.isNull()||v.isUndefined())return {};if(!v.isObject())return v.isString()?v.toString():QString::fromUtf8(QJsonDocument(QJsonArray{v}).toJson(QJsonDocument::Compact)).mid(1).chopped(1);auto o=v.toObject();if(auto n=number(o))return decimal(n->coefficient,n->scale);if(o["kind"]=="singlePoint")return o["value"].toBool()?"1":"0";if(o.contains("code"))return o["code"].toString();return o["value"].toString();}
struct Reducer::Impl {
 Request request;QJsonObject point;std::function<bool(const QJsonObject &)> writeRow; qint64 from,end,next,cutoff;std::optional<Sample> latest;bool okay=true;int segmentIndex=0;QString segment;
 struct Stat {QString date,segment;Number sum;int valid=0;std::optional<Sample> min,max;};std::map<QString,Stat> stats;QMap<QString,QJsonArray> hourlyEvidence;
 Impl(Request r,QJsonObject p,QDateTime now,std::function<bool(const QJsonObject &)> e):request(r),point(p),writeRow(e),from(midnight(r.fromDate)),end(midnight(r.throughDate.addDays(1))),next(from),cutoff(std::min(end,now.toSecsSinceEpoch()+1)){}
 QString date(qint64 t){return localTime(t).left(10);}
 QJsonObject base(QString type){return {{"type",type},{"pointId",point["pointId"]},{"name",point["name"]},{"unit",point["unit"]}};}
 Stat &stat(const QString &d,const Sample &s){auto key=d+"/"+QString::number(segmentIndex);auto &x=stats[key];x.date=d;x.segment=QString::number(segmentIndex)+":"+s.segment;return x;}
 bool grid(qint64 t){
  auto row=base("hourly");row["time"]=localTime(t);row["value"]=QJsonValue::Null;QString reason="missing";
  if(latest){auto &s=*latest;const bool age=t-s.seconds<=request.toleranceMinutes*60;reason=!age?"expired":!s.valid?"badQuality":"valid";row["unit"]=s.evidence.contains("unit")?s.evidence["unit"]:point["unit"];row["sampleTime"]=localTime(s.seconds,s.nanos);row["evidence"]=s.evidence;row["segment"]=QString::number(segmentIndex)+":"+s.segment;
   if(point.contains("retainedFrom")&&(point["retainedFrom"].toString().toLongLong()>t||(point["retainedFrom"].toString().toLongLong()==t&&point["retainedNanos"].toInt()>0)))reason="retainedGap";
   if(reason=="valid"){row["value"]=s.value;if(number(s.value)){for(auto d:{date(t),QString("total")}){auto &x=stat(d,s);add(x.sum,*number(s.value));++x.valid;}}}}
  if(reason=="missing"&&!point["historyEnabled"].toBool(true))reason="historyDisabled";
  if(point.contains("retainedFrom")&&point["retainedFrom"].toString().toLongLong()>t)reason="retainedGap";
  row["status"]=reason;if(request.kind=="statistics")hourlyEvidence[date(t)].append(row);return request.kind!="hourly"||writeRow(row);
 }
};
Reducer::Reducer(Request r,QJsonObject p,QDateTime now,std::function<bool(const QJsonObject &)> e):m(std::make_unique<Impl>(r,p,now,e)){}
Reducer::~Reducer()=default;
bool Reducer::consume(const Sample &s){auto &x=*m;if(!x.okay)return false;
 if(x.latest&&(s.seconds<x.latest->seconds||(s.seconds==x.latest->seconds&&s.nanos<x.latest->nanos)))return x.okay=false;
 while(x.next<x.cutoff&&(x.next<s.seconds||(x.next==s.seconds&&s.nanos>0))){if(!x.grid(x.next))return x.okay=false;x.next+=3600;}
 if(x.stats.size()>MaximumRows)return x.okay=false;
 if(x.segment!=s.segment){x.segment=s.segment;++x.segmentIndex;}x.latest=s;
 if(s.seconds>=x.from&&s.seconds<x.cutoff&&s.valid&&number(s.value))for(auto d:{x.date(s.seconds),QString("total")}){auto &a=x.stat(d,s);if(!a.min||compare(*number(s.value),*number(a.min->value))<0)a.min=s;if(!a.max||compare(*number(s.value),*number(a.max->value))>0)a.max=s;}
 return true;
}
bool Reducer::finish(){auto &x=*m;if(!x.okay)return false;while(x.next<x.cutoff){if(!x.grid(x.next))return false;x.next+=3600;}if(x.request.kind!="statistics")return true;
 QSet<QString> days;
 for(const auto &[key,a]:x.stats){auto row=x.base("statistics");row["date"]=a.date;row["segment"]=a.segment;row["validSlots"]=a.valid;auto start=a.date=="total"?x.from:midnight(QDate::fromString(a.date,Qt::ISODate));auto end=a.date=="total"?x.cutoff:std::min(x.cutoff,start+86400);row["expectedSlots"]=int(std::max<qint64>(0,(end-start+3599)/3600));row["mean"]=a.valid?QJsonValue(mean(a.sum,a.valid)):QJsonValue(QJsonValue::Null);row["status"]=a.valid?"valid":"missing";
  row["unit"]=a.min&&a.min->evidence.contains("unit")?a.min->evidence["unit"]:x.point["unit"];row["minimum"]=a.min?QJsonValue(a.min->value):QJsonValue(QJsonValue::Null);row["maximum"]=a.max?QJsonValue(a.max->value):QJsonValue(QJsonValue::Null);row["minimumTime"]=a.min?localTime(a.min->seconds,a.min->nanos):QString{};row["maximumTime"]=a.max?localTime(a.max->seconds,a.max->nanos):QString{};
  row["evidence"]=QJsonObject{{"minimum",a.min?QJsonValue(a.min->evidence):QJsonValue(QJsonValue::Null)},{"maximum",a.max?QJsonValue(a.max->evidence):QJsonValue(QJsonValue::Null)},{"meanRounding","18 decimal places, half away from zero"}};if(a.date!="total"&&!days.contains(a.date)){auto evidence=row["evidence"].toObject();evidence["hours"]=x.hourlyEvidence.value(a.date);row["evidence"]=evidence;}days.insert(a.date);if(!x.writeRow(row))return false;
 }
 for(qint64 t=x.from;t<x.cutoff;t+=86400){auto d=x.date(t);if(days.contains(d))continue;auto row=x.base("statistics");row["date"]=d;row["validSlots"]=0;row["expectedSlots"]=int((std::min(x.cutoff,t+86400)-t+3599)/3600);row["status"]=x.point["historyEnabled"].toBool(true)?"missing":"historyDisabled";row["evidence"]=QJsonObject{{"hours",x.hourlyEvidence.value(d)}};for(auto h:x.hourlyEvidence.value(d))if(h.toObject()["status"]=="valid")row["status"]="nonNumeric";if(!x.writeRow(row))return false;}
 if(!days.contains("total")){auto row=x.base("statistics");row["date"]="total";row["validSlots"]=0;row["expectedSlots"]=int(std::max<qint64>(0,(x.cutoff-x.from+3599)/3600));row["status"]=x.point["historyEnabled"].toBool(true)?"missing":"historyDisabled";if(!x.writeRow(row))return false;}
 return true;
}
}
