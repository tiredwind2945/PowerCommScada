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
 struct Stat {
  QString segment;
  QJsonValue unit;
  Number sum;
  int expected=0,valid=0,numeric=0,retained=0;
  std::optional<Sample> min,max;
  QJsonArray hours;
 };
 std::map<std::pair<QString,int>,Stat> stats;
 std::optional<std::pair<qint64,quint32>> retentionStart;
 QString retentionLabel;
 Impl(Request r,QJsonObject p,QDateTime now,std::function<bool(const QJsonObject &)> e):request(r),point(p),writeRow(e),from(midnight(r.fromDate)),end(midnight(r.throughDate.addDays(1))),next(from),cutoff(std::min(end,now.toSecsSinceEpoch()+1)){
  if(point.contains("retainedFrom")){
   retentionStart.emplace(point["retainedFrom"].toString().toLongLong(),quint32(point["retainedNanos"].toInt()));
   retentionLabel=localTime(retentionStart->first,retentionStart->second);
  }
 }
 bool cleared(qint64 seconds,quint32 nanos=0) const {
  return retentionStart && std::pair{seconds,nanos}<*retentionStart;
 }
 QString date(qint64 t){return localTime(t).left(10);}
 QJsonObject base(QString type){return {{"type",type},{"pointId",point["pointId"]},{"name",point["name"]},{"unit",point["unit"]}};}
 QString segmentLabel() const {return latest?QString::number(segmentIndex)+":"+segment:QString{};}
 QJsonValue unit(const Sample &s) const {if(s.makeAcquiredEvidence)return s.acquiredUnit;return s.evidence.contains("unit")?s.evidence["unit"]:point["unit"];}
 Stat &stat(const QString &date){
  auto &result=stats[{date,latest?segmentIndex:-1}];
  result.segment=segmentLabel();
  result.unit=latest?unit(*latest):point["unit"];
  return result;
 }
 bool grid(qint64 t){
  auto row=base("hourly");
  row["time"]=localTime(t);
  row["value"]=QJsonValue::Null;
  QString reason=point["historyEnabled"].toBool(true)?"missing":"historyDisabled";
  if(latest){
   const auto &sample=*latest;
   const bool inTolerance=t-sample.seconds<=request.toleranceMinutes*60;
   reason=!inTolerance?"expired":!sample.valid?"badQuality":"valid";
   row["unit"]=unit(sample);
   row["sampleTime"]=localTime(sample.seconds,sample.nanos);
   row["evidence"]=sample.sourceEvidence();
   row["segment"]=segmentLabel();
  }
  // The window is inclusive at t and at its tolerance floor. If it
  // overlaps deleted history and has no surviving candidate, do not
  // attribute the incomplete data to a collection failure.
  if(cleared(t)||(!latest&&cleared(t-request.toleranceMinutes*60))){
   reason="retainedGap";
   row["retainedFrom"]=retentionLabel;
  }
  if(reason=="valid")row["value"]=latest->value;
  row["status"]=reason;
  if(request.kind!="statistics")return request.kind!="hourly"||writeRow(row);

  auto &day=stat(date(t));
  auto &total=stat("total");
  day.hours.append(row);
  ++day.expected;
  ++total.expected;
  if(reason=="retainedGap"){++day.retained;++total.retained;}
  if(reason=="valid"){
   const auto value=number(latest->value);
   for(auto *result:{&day,&total}){
    ++result->valid;
    if(value){add(result->sum,*value);++result->numeric;}
   }
  }
  return true;
 }
};
Reducer::Reducer(Request r,QJsonObject p,QDateTime now,std::function<bool(const QJsonObject &)> e):m(std::make_unique<Impl>(r,p,now,e)){}
Reducer::~Reducer()=default;
bool Reducer::consume(const Sample &s){auto &x=*m;if(!x.okay)return false;
 if(x.latest&&(s.seconds<x.latest->seconds||(s.seconds==x.latest->seconds&&s.nanos<x.latest->nanos)))return x.okay=false;
 // Neither extrema nor sample evidence may use values below the frozen floor.
 if(x.cleared(s.seconds,s.nanos))return true;
 while(x.next<x.cutoff&&(x.next<s.seconds||(x.next==s.seconds&&s.nanos>0))){if(!x.grid(x.next))return x.okay=false;x.next+=3600;}
 if(x.stats.size()>MaximumRows)return x.okay=false;
 if(x.segment!=s.segment){x.segment=s.segment;++x.segmentIndex;}x.latest=s;
 if(x.request.kind=="statistics"&&s.seconds>=x.from&&s.seconds<x.cutoff&&s.valid){
  if(const auto value=number(s.value)){
   for(const auto &date:{x.date(s.seconds),QString("total")}){
    auto &result=x.stat(date);
    if(!result.min||compare(*value,*number(result.min->value))<0)result.min=s;
    if(!result.max||compare(*value,*number(result.max->value))>0)result.max=s;
   }
  }
 }
 return true;
}
bool Reducer::finish(){
 auto &x=*m;
 if(!x.okay)return false;
 while(x.next<x.cutoff){
  if(!x.grid(x.next))return false;
  x.next+=3600;
 }
 if(x.request.kind!="statistics")return true;
 if(x.stats.empty())x.stat("total");
 for(const auto &[key,result]:x.stats){
  auto row=x.base("statistics");
  row["date"]=key.first;
  row["segment"]=result.segment;
  row["unit"]=result.unit;
  row["validSlots"]=result.valid;
  row["expectedSlots"]=result.expected;
  row["retainedSlots"]=result.retained;
  if(result.retained)row["retainedFrom"]=x.retentionLabel;
  row["mean"]=result.numeric?QJsonValue(mean(result.sum,result.numeric)):QJsonValue(QJsonValue::Null);
  row["status"]=result.numeric?"valid":result.valid?"nonNumeric":
      result.retained==result.expected&&result.retained?"retainedGap":result.retained?"partialRetainedGap":
      result.segment.isEmpty()&&!x.point["historyEnabled"].toBool(true)?"historyDisabled":"missing";
  row["minimum"]=result.min?QJsonValue(result.min->value):QJsonValue(QJsonValue::Null);
  row["maximum"]=result.max?QJsonValue(result.max->value):QJsonValue(QJsonValue::Null);
  row["minimumTime"]=result.min?localTime(result.min->seconds,result.min->nanos):QString{};
  row["maximumTime"]=result.max?localTime(result.max->seconds,result.max->nanos):QString{};
  QJsonObject evidence{{"minimum",result.min?QJsonValue(result.min->sourceEvidence()):QJsonValue(QJsonValue::Null)},
                       {"maximum",result.max?QJsonValue(result.max->sourceEvidence()):QJsonValue(QJsonValue::Null)},
                       {"meanRounding","18 decimal places, half away from zero"}};
  if(key.first!="total")evidence["hours"]=result.hours;
  row["evidence"]=evidence;
  if(!x.writeRow(row))return false;
 }
 return true;
}
}
