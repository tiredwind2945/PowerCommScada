#pragma once
#include "MmsPartitionInputsPrivate.h"
#include "powercommscada/alarm/AlarmRuleRecord.h"
#include "powercommscada/integration/forward/RuntimeModelValidator.h"
#include <QSqlQuery>
#include <QVariant>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>

namespace powercommscada::persistence::mysql::alarm_mms_private {
inline bool matches(const alarm::AlarmRule &rule, const integration::forward_::PublishedInputBinding &input)
{
    using Kind = alarm::AlarmConditionKind;
    if (!input.enabled || input.sourceProtocol != u"iec61850" || input.bindingId != rule.bindingId
        || input.channelId != rule.channelId) return false;
    const auto kind = alarm::alarmRuleSourceKind(rule);
    return kind == Kind::CrossPoint || kind == Kind::ChannelConnectionLost || kind == Kind::NodeConnectionLost || (kind == Kind::QualityAbnormal && (input.valueKind == u"doublePoint" || input.valueKind == u"singlePoint" || input.valueKind == u"float64" || input.valueKind == u"int64"))
        || (kind == Kind::DoublePointEquals && input.valueKind == u"doublePoint")
        || (kind == Kind::BooleanEquals && input.valueKind == u"singlePoint")
        || ((kind == Kind::AnalogHigh || kind == Kind::AnalogLow) && input.valueKind == u"float64")
        || ((kind == Kind::IntegerHigh || kind == Kind::IntegerLow) && input.valueKind == u"int64");
}
inline bool currentSource(QSqlDatabase &db, const alarm::AlarmRule &rule, quint64 revisionVersion)
{
    QSqlQuery query(db);
    query.prepare(QStringLiteral("SELECT model_json,model_sha256 FROM project_node_runtime_artifacts WHERE revision_id=? AND node_id=? AND source_row_version=?"));
    query.addBindValue(rule.configRevision); query.addBindValue(rule.nodeId); query.addBindValue(QVariant::fromValue(revisionVersion));
    if (!query.exec()) return false;
    if (!query.next()) {
        if (query.lastError().isValid()) return false;
        QHash<QString,integration::forward_::PublishedInputBinding> inputs;
        return appendMmsPartitionInputs(db,rule.projectId,rule.configRevision,rule.nodeId,
            revisionVersion,{rule.pointId},inputs) && inputs.contains(rule.pointId) && matches(rule,inputs.value(rule.pointId));
    }
    const auto bytes = query.value(0).toByteArray();
    if (QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex() != query.value(1).toByteArray()) return false;
    QHash<QString,integration::forward_::PublishedInputBinding> inputs;
    integration::forward_::FrameworkAppRuntimeModelValidator validator;
    return validator.inputBindings(bytes,&inputs) && inputs.contains(rule.pointId) && matches(rule,inputs.value(rule.pointId));
}
// Called under the existing revision lock before replacing an advanced artifact.
inline bool referencesMatch(QSqlDatabase &db, QStringView project, QStringView revision, QStringView node,
    const QHash<QString,integration::forward_::PublishedInputBinding> &inputs)
{
    QSqlQuery query(db);
    query.prepare(QStringLiteral("SELECT a.rule_id,a.rule_version,a.point_id,a.binding_id,a.channel_id,a.conditions_json FROM project_alarm_rules a JOIN project_channels c ON c.revision_id=a.revision_id AND c.channel_id=a.channel_id WHERE a.revision_id=? AND a.node_id=? AND c.protocol_id='iec61850' LIMIT %1").arg(alarm::MaximumConfiguredAlarmRules + 1));
    query.addBindValue(revision.toString()); query.addBindValue(node.toString());
    if (!query.exec()) return false;
    int count=0;
    while (query.next()) {
        if (++count > alarm::MaximumRevisionAlarmRules) return false;
        auto object=QJsonDocument::fromJson(query.value(5).toByteArray()).object();
        for (const auto &key : {"projectId","configRevision","nodeId","ruleId","ruleVersion","pointId","bindingId","channelId"})
            if (object.contains(key)) return false;
        object["projectId"]=project.toString();object["configRevision"]=revision.toString();object["nodeId"]=node.toString();
        object["ruleId"]=query.value(0).toString();object["ruleVersion"]=query.value(1).toString();object["pointId"]=query.value(2).toString();object["bindingId"]=query.value(3).toString();object["channelId"]=query.value(4).toString();
        alarm::AlarmRule rule;
        if (!alarm::decodeAlarmRule(QJsonDocument(object).toJson(QJsonDocument::Compact),&rule)
            || !inputs.contains(rule.pointId) || !matches(rule,inputs.value(rule.pointId))) return false;
    }
    return true;
}
}
