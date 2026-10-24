#include "powercommscada/project/AlarmRulePackageCodec.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

namespace powercommscada::project {
namespace {
bool fail(QStringView message, QString *error)
{
    if (error) *error = message.toString();
    return false;
}
void disablePhysicalAssignment(alarm::AlarmRuleRecord *record)
{
    if(!record->rule.calculation)record->rule.nodeId = QStringLiteral("unassigned");
    record->enabled = false;
    record->rowVersion = 1;
}
}
PackageParticipantDescriptor AlarmRulePackageCodec::descriptor()
{
    return {QStringLiteral("alarm.rules"), QStringLiteral("alarm"), SchemaVersion,
        {QStringLiteral("project.revisions"), QStringLiteral("project.logicalPoints"), QStringLiteral("project.channels")},
        {PackageCoverage::FullProject, PackageCoverage::FullBackup}};
}
QByteArray AlarmRulePackageCodec::encode(const alarm::AlarmRuleRecord &source, PackageCoverage coverage)
{
    // Sanitized point templates omit source bindings, so a rule cannot claim
    // a valid physical source reference in that coverage yet.
    if (coverage == PackageCoverage::SanitizedTemplate || !alarm::validateAlarmRuleRecord(source)) return {};
    auto record = source;
    return QJsonDocument(QJsonObject{{"recordType", "alarmRule"}, {"schemaVersion", int(SchemaVersion)},
        {"rowVersion", QString::number(record.rowVersion)}, {"enabled", record.enabled},
        {"rule", QJsonDocument::fromJson(alarm::encodeAlarmRule(record.rule)).object()}}).toJson(QJsonDocument::Compact);
}
bool AlarmRulePackageCodec::decode(QByteArrayView payload, ProjectPackageImportMode mode,
    const ReferenceRewriteMap &rewrites, alarm::AlarmRuleRecord *record, QString *error)
{
    if (!record || payload.isEmpty() || payload.size() > alarm::MaximumAlarmRuleBytes + 1024)
        return fail(u"告警规则包记录为空或超过大小限制", error);
    QJsonParseError parse;
    const auto document = QJsonDocument::fromJson(payload.toByteArray(), &parse);
    if (parse.error != QJsonParseError::NoError || !document.isObject()) return fail(u"告警规则包不是有效 JSON 对象", error);
    const auto object = document.object();
    const QSet<QString> keys{"recordType", "schemaVersion", "rowVersion", "enabled", "rule"};
    if (object.size() != keys.size()) return fail(u"告警规则包字段不完整", error);
    for (auto it = object.begin(); it != object.end(); ++it)
        if (!keys.contains(it.key())) return fail(u"告警规则包包含未知字段", error);
    if (object.value("recordType").toString() != u"alarmRule" || !object.value("schemaVersion").isDouble()
        || object.value("schemaVersion").toDouble() != SchemaVersion || !object.value("enabled").isBool()
        || !object.value("rule").isObject()) return fail(u"告警规则包类型、版本或字段无效", error);
    bool numeric = false;
    const auto rowVersion = object.value("rowVersion").toString().toULongLong(&numeric);
    if (!numeric || !rowVersion || QString::number(rowVersion) != object.value("rowVersion").toString())
        return fail(u"告警规则包行版本无效", error);
    alarm::AlarmRuleRecord result;
    result.rowVersion = rowVersion; result.enabled = object.value("enabled").toBool();
    if (!alarm::decodeAlarmRule(QJsonDocument(object.value("rule").toObject()).toJson(QJsonDocument::Compact), &result.rule, error)
        || !alarm::validateAlarmRuleRecord(result)) return fail(u"告警规则包规则无效", error);
    if (mode == ProjectPackageImportMode::Clone) {
        if(result.rule.calculation)for(auto &id:result.rule.calculation->dependencies){const auto target=rewrites.rewrite(u"logicalPoint",id);if(target.isEmpty())return fail(u"计算告警克隆缺少依赖点重写",error);id=target;}

        for(auto &ref:result.rule.inputs)for(const auto &entry:{std::pair{u"alarmRule",&ref.ruleId},std::pair{u"logicalPoint",&ref.pointId},std::pair{u"sourceBinding",&ref.bindingId},std::pair{u"channel",&ref.channelId}}){
            const auto target=rewrites.rewrite(entry.first,*entry.second);if(target.isEmpty())return fail(u"跨点克隆缺少稳定引用重写",error);*entry.second=target;
        }

        if (result.rule.inhibition) {
            auto &ref = *result.rule.inhibition;
            for (const auto &entry : {std::pair{u"alarmRule", &ref.ruleId}, std::pair{u"logicalPoint", &ref.pointId},
                    std::pair{u"sourceBinding", &ref.bindingId}, std::pair{u"channel", &ref.channelId}}) {
                const auto target = rewrites.rewrite(entry.first, *entry.second);
                if (target.isEmpty()) return fail(u"克隆条件抑制缺少稳定 ID 引用重写", error);
                *entry.second = target;
            }
        }
        for (const auto &entry : {std::pair{u"project", &result.rule.projectId},
                std::pair{u"projectRevision", &result.rule.configRevision},
                std::pair{u"logicalPoint", &result.rule.pointId}, std::pair{u"sourceBinding", &result.rule.bindingId},
                std::pair{u"channel", &result.rule.channelId}, std::pair{u"alarmRule", &result.rule.ruleId}}) {
            if(result.rule.calculation&&(entry.first==u"sourceBinding"||entry.first==u"channel"))continue;
            const auto target = rewrites.rewrite(entry.first, *entry.second);
            if (target.isEmpty()) return fail(u"克隆告警规则缺少稳定 ID 引用重写", error);
            *entry.second = target;
        }
    }
    if (mode != ProjectPackageImportMode::BackupRestore) disablePhysicalAssignment(&result);
    if (!alarm::validateAlarmRuleRecord(result)) return fail(u"重写后的告警规则包无效", error);
    *record = std::move(result);
    if (error) error->clear();
    return true;
}
} // namespace powercommscada::project
