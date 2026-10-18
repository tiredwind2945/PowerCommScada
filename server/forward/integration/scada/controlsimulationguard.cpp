#include "controlsimulationguard.h"
#include <QDateTime>
#include <QStringList>
#include <QRegularExpression>
#include <algorithm>
namespace PowerCommForwarder::Scada {
namespace {
struct ExactDecimal { bool negative=false; QString digits; int exponent=0; };
bool decimal(QStringView text, ExactDecimal *out) {
    static const QRegularExpression expression(QStringLiteral("\\A-?(0|[1-9][0-9]*)(\\.[0-9]+)?([eE][+-]?[0-9]+)?\\z"));
    if (text.isEmpty() || text.size() > 64 || !expression.match(text.toString()).hasMatch()) return false;
    ExactDecimal number;auto mantissa=text.toString();number.negative=mantissa.startsWith('-');
    if(number.negative)mantissa.remove(0,1);
    const auto scientific=mantissa.indexOf(QRegularExpression(QStringLiteral("[eE]")));
    if(scientific>=0){bool ok=false;number.exponent=mantissa.mid(scientific+1).toInt(&ok);
        if(!ok||number.exponent < -308||number.exponent > 308)return false;mantissa.truncate(scientific);}
    const auto dot=mantissa.indexOf('.');
    if(dot>=0){number.exponent-=mantissa.size()-dot-1;mantissa.remove(dot,1);}
    while(mantissa.size()>1&&mantissa.front()=='0')mantissa.remove(0,1);
    if(mantissa=="0"){number.negative=false;number.exponent=0;}
    else while(mantissa.size()>1&&mantissa.back()=='0'){mantissa.chop(1);++number.exponent;}
    number.digits=mantissa;*out=std::move(number);return true;
}
int compare(const ExactDecimal &left,const ExactDecimal &right) {
    if(left.negative!=right.negative)return left.negative?-1:1;
    int result=0;
    if(left.digits=="0"||right.digits=="0")result=left.digits==right.digits?0:left.digits=="0"?-1:1;
    else {
        const int leftMagnitude=left.digits.size()+left.exponent,rightMagnitude=right.digits.size()+right.exponent;
        if(leftMagnitude!=rightMagnitude)result=leftMagnitude<rightMagnitude?-1:1;
        else {const auto length=std::max(left.digits.size(),right.digits.size());
            for(qsizetype i=0;i<length;++i){const QChar a=i<left.digits.size()?left.digits[i]:QChar('0');const QChar b=i<right.digits.size()?right.digits[i]:QChar('0');
                if(a!=b){result=a<b?-1:1;break;}}
        }
    }
    return left.negative?-result:result;
}

bool exact(const QJsonObject&o,std::initializer_list<const char*> keys){if(o.size()!=qsizetype(keys.size()))return false;for(auto key:keys)if(!o.contains(QLatin1String(key)))return false;return true;}
bool uuid(QString text){static const QRegularExpression p(QStringLiteral("\\A[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}\\z"));return p.match(text).hasMatch();}
bool integer(QString text,qint64*out){static const QRegularExpression p(QStringLiteral("\\A(0|-?[1-9][0-9]*)\\z"));if(!p.match(text).hasMatch())return false;bool ok=false;*out=text.toLongLong(&ok);return ok;}
}
bool validSimulationControlCommand(const QJsonObject &c){
    if(!exact(c,{"schemaVersion","projectId","commandId","idempotencyKey","target","parameter","actor","deadline","approver","requestSha256","createdAt","updatedAt","approvedAt","executionGeneration","rowVersion","status","reasonCode","archived"})||c.value("schemaVersion")!=QJsonValue(1))return false;
    auto t=c.value("target").toObject(),p=c.value("parameter").toObject(),a=c.value("actor").toObject(),b=c.value("approver").toObject();
    const bool system=a.value("subjectType")==QJsonValue("system");
    if(system && (t.value("approvalRequired")!=QJsonValue(false) || !c.value("commandId").toString().startsWith("s.")))return false;
    if(!exact(t,{"targetId","equipmentId","nodeId","pointId","targetBindingId","action","parameterType","minimum","maximum","approvalRequired","configRevision","sourceGeneration","enabled","executionMode"})
        ||!exact(p,{"type","value"})||!(system?exact(a,{"actorId","sessionId","authzVersion","subjectType"}):exact(a,{"actorId","sessionId","authzVersion"}))||!exact(b,{"actorId","sessionId","authzVersion"})
        ||!(system?a.value("sessionId")==QJsonValue(""):uuid(a.value("sessionId").toString()))||!p.value("value").isString()||!t.value("approvalRequired").isBool())return false;
    const auto action=t.value("action").toString(),type=p.value("type").toString(),value=p.value("value").toString();
    if(!QStringList{"open","close","start","stop","setpoint"}.contains(action)||type!=t.value("parameterType").toString()||value.size()>64)return false;
    if(action!="setpoint"){if(type!="none"||!value.isEmpty())return false;}
    else if(type=="boolean"){if(value!="true"&&value!="false")return false;}
    else if(type=="int64"){qint64 v=0,lo=0,hi=0;if(!integer(value,&v)||!integer(t.value("minimum").toString(),&lo)||!integer(t.value("maximum").toString(),&hi)||lo>hi||v<lo||v>hi)return false;}
    else if(type=="decimal"){ExactDecimal v,lo,hi;if(!decimal(value,&v)||!decimal(t.value("minimum").toString(),&lo)||!decimal(t.value("maximum").toString(),&hi)||compare(lo,hi)>0||compare(v,lo)<0||compare(v,hi)>0)return false;}
    else return false;
    if((type=="none"||type=="boolean")&&(!t.value("minimum").toString().isEmpty()||!t.value("maximum").toString().isEmpty()))return false;
    const auto created=QDateTime::fromString(c.value("createdAt").toString(),Qt::ISODateWithMs),deadline=QDateTime::fromString(c.value("deadline").toString(),Qt::ISODateWithMs);
    if(!created.isValid()||!deadline.isValid()||deadline<=created||deadline>created.addSecs(300))return false;
    if(t.value("approvalRequired").toBool()){
        const auto approved=QDateTime::fromString(c.value("approvedAt").toString(),Qt::ISODateWithMs);
        if(b.value("actorId").toString().isEmpty()||a.value("actorId")==b.value("actorId")||!uuid(b.value("sessionId").toString())||!approved.isValid()||approved<created||approved>=deadline)return false;
    }
    return true;
}
}
