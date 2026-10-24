#include "powercommscada/alarm/CalculatedAlarmEvidence.h"
#include <QJsonArray>
#include <QRegularExpression>
#include <QSet>
#include <limits>
#include <tuple>
namespace powercommscada::alarm {
namespace {
bool exact(const QJsonObject &o,const QSet<QString> &keys){const auto names=o.keys();return QSet<QString>(names.begin(),names.end())==keys;}
bool id(const QJsonValue &v,bool empty=false){static const QRegularExpression p(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9_.:-]{0,63}\\z"));return v.isString()&&((empty&&v.toString().isEmpty())||p.match(v.toString()).hasMatch());}
bool number(const QJsonValue &v,quint64 *out){bool ok=false;auto n=v.toString().toULongLong(&ok);if(!v.isString()||!ok||QString::number(n)!=v.toString())return false;*out=n;return true;}
QJsonObject at(realtime::UtcInstant t){return {{"seconds",QString::number(t.seconds)},{"nanos",int(t.nanos)}};}
bool instant(const QJsonValue &v,realtime::UtcInstant *out){const auto o=v.toObject();bool ok=false;out->seconds=o["seconds"].toString().toLongLong(&ok);if(!exact(o,{"seconds","nanos"})||!ok||QString::number(out->seconds)!=o["seconds"].toString()||!o["nanos"].isDouble()||o["nanos"].toDouble()!=o["nanos"].toInt()||o["nanos"].toInt()<0||o["nanos"].toInt()>999999999)return false;out->nanos=quint32(o["nanos"].toInt());return true;}
QString kind(AlarmTransitionKind value){return value==AlarmTransitionKind::Activated?QStringLiteral("activated"):value==AlarmTransitionKind::Recovered?QStringLiteral("recovered"):QStringLiteral("acknowledged");}
}
bool calculatedAlarmEvidence(const AlarmRule &rule,const QJsonObject &e,history::HistorySample *out) {
    history::HistorySample sample;if(!rule.calculation||!validateAlarmRule(rule)||!history::HistorySampleCodec::fromCalculated(e,&sample)||sample.identity.projectId!=rule.projectId||sample.identity.configRevision!=rule.configRevision||sample.point.pointId!=rule.pointId||sample.sequence==std::numeric_limits<quint64>::max()||e["definitionSha256"]!=rule.calculation->definitionSha256)return false;
    QSet<QString> dependencies;for(const auto &id:e["dependencies"].toArray())dependencies.insert(id.toString());if(dependencies!=QSet<QString>(rule.calculation->dependencies.begin(),rule.calculation->dependencies.end()))return false;
    if(out)*out=std::move(sample);return true;
}
QJsonObject calculatedAlarmStateJson(const AlarmState &s) {
    return {{"sourceKind","calculated"},{"rowVersion",QString::number(s.rowVersion)},{"synchronized",s.synchronized},{"active",s.active},{"acknowledged",s.acknowledged},{"indeterminate",s.indeterminate},{"occurrenceId",s.occurrenceId},{"acknowledgedBy",s.acknowledgedBy},{"acknowledgementId",s.acknowledgementId},{"acknowledgedTime",s.acknowledgedTime?QJsonValue(at(*s.acknowledgedTime)):QJsonValue(QJsonValue::Null)},{"lastSequence",QString::number(s.lastSequence)},{"calculationEvidence",s.calculationEvidence?QJsonValue(*s.calculationEvidence):QJsonValue(QJsonValue::Null)}};
}
bool readCalculatedAlarmState(const AlarmRule &rule,const QJsonObject &o,AlarmState *out) {
    if(!out||!exact(o,{"sourceKind","rowVersion","synchronized","active","acknowledged","indeterminate","occurrenceId","acknowledgedBy","acknowledgementId","acknowledgedTime","lastSequence","calculationEvidence"})||o["sourceKind"]!=QJsonValue("calculated")||!o["calculationEvidence"].isObject())return false;
    AlarmState s;history::HistorySample sample;if(!calculatedAlarmEvidence(rule,o["calculationEvidence"].toObject(),&sample)||!number(o["rowVersion"],&s.rowVersion)||!s.rowVersion||s.rowVersion>=std::numeric_limits<quint64>::max()||!number(o["lastSequence"],&s.lastSequence)||s.lastSequence!=sample.sequence)return false;
    for(const auto &key:{"synchronized","active","acknowledged","indeterminate"})if(!o[key].isBool())return false;
    for(const auto &key:{"occurrenceId","acknowledgedBy","acknowledgementId"})if(!id(o[key],true))return false;
    s.synchronized=o["synchronized"].toBool();s.active=o["active"].toBool();s.acknowledged=o["acknowledged"].toBool();s.indeterminate=o["indeterminate"].toBool();s.occurrenceId=o["occurrenceId"].toString();s.acknowledgedBy=o["acknowledgedBy"].toString();s.acknowledgementId=o["acknowledgementId"].toString();
    if(!o["acknowledgedTime"].isNull()){realtime::UtcInstant t;if(!instant(o["acknowledgedTime"],&t))return false;s.acknowledgedTime=t;}
    if((s.active||s.acknowledged)&&s.occurrenceId.isEmpty())return false;
    if(s.acknowledged?(!id(o["acknowledgedBy"])||!id(o["acknowledgementId"])||!s.acknowledgedTime):(!s.acknowledgedBy.isEmpty()||!s.acknowledgementId.isEmpty()||s.acknowledgedTime))return false;
    s.calculationEvidence=o["calculationEvidence"].toObject();s.identity=sample.identity;s.lastPoint=sample.point;
    const auto condition=(*s.calculationEvidence)["value"].isNull()?AlarmCondition::Indeterminate:evaluateAlarmCondition(rule,sample.point,s.active);
    if(condition==AlarmCondition::Invalid||(s.synchronized?(s.indeterminate||condition==AlarmCondition::Indeterminate||s.active!=(condition==AlarmCondition::Abnormal)):!s.indeterminate))return false;
    *out=std::move(s);return true;
}
QJsonObject calculatedAlarmTransitionJson(const AlarmTransition &t) {
    return {{"sourceKind","calculated"},{"transitionId",t.transitionId},{"occurrenceId",t.occurrenceId},{"projectId",t.projectId},{"ruleId",t.ruleId},{"ruleVersion",t.ruleVersion},{"configRevision",t.configRevision},{"pointId",t.pointId},{"kind",kind(t.kind)},{"inputId",t.inputId},{"operatorId",t.operatorId},{"sequence",QString::number(t.sequence)},{"processedTime",at(t.processedTime)},{"calculationEvidence",t.calculationEvidence?QJsonValue(*t.calculationEvidence):QJsonValue(QJsonValue::Null)}};
}
bool readCalculatedAlarmTransition(const AlarmRule &rule,const QJsonObject &o,AlarmTransition *out) {
    if(!out||!exact(o,{"sourceKind","transitionId","occurrenceId","projectId","ruleId","ruleVersion","configRevision","pointId","kind","inputId","operatorId","sequence","processedTime","calculationEvidence"})||o["sourceKind"]!=QJsonValue("calculated")||!o["calculationEvidence"].isObject())return false;
    AlarmTransition t;history::HistorySample sample;if(!calculatedAlarmEvidence(rule,o["calculationEvidence"].toObject(),&sample)||!number(o["sequence"],&t.sequence)||t.sequence!=sample.sequence||!instant(o["processedTime"],&t.processedTime))return false;
    for(const auto &key:{"transitionId","occurrenceId","projectId","ruleId","ruleVersion","configRevision","pointId","inputId"})if(!id(o[key]))return false;
    if(!id(o["operatorId"],true))return false;
    t.transitionId=o["transitionId"].toString();t.occurrenceId=o["occurrenceId"].toString();t.projectId=o["projectId"].toString();t.ruleId=o["ruleId"].toString();t.ruleVersion=o["ruleVersion"].toString();t.configRevision=o["configRevision"].toString();t.pointId=o["pointId"].toString();t.inputId=o["inputId"].toString();t.operatorId=o["operatorId"].toString();
    const auto name=o["kind"].toString();if(name==u"activated")t.kind=AlarmTransitionKind::Activated;else if(name==u"recovered")t.kind=AlarmTransitionKind::Recovered;else if(name==u"acknowledged")t.kind=AlarmTransitionKind::Acknowledged;else return false;
    if(t.projectId!=rule.projectId||t.ruleId!=rule.ruleId||t.ruleVersion!=rule.ruleVersion||t.configRevision!=rule.configRevision||t.pointId!=rule.pointId||std::tie(t.processedTime.seconds,t.processedTime.nanos)<std::tie(sample.point.receivedTime.seconds,sample.point.receivedTime.nanos))return false;
    t.calculationEvidence=o["calculationEvidence"].toObject();t.identity=sample.identity;t.point=sample.point;
    if(t.kind==AlarmTransitionKind::Acknowledged){if(t.operatorId.isEmpty())return false;}else {if(!t.operatorId.isEmpty()||t.inputId!=u"calculated-live"||(*t.calculationEvidence)["availability"]!=QJsonValue("current"))return false;const auto condition=evaluateAlarmCondition(rule,t.point,t.kind==AlarmTransitionKind::Recovered);if(condition!=(t.kind==AlarmTransitionKind::Activated?AlarmCondition::Abnormal:AlarmCondition::Normal))return false;}
    *out=std::move(t);return true;
}
}
