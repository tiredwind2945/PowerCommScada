#include "powercommscada/statistics/StatisticsPlan.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <algorithm>

namespace powercommscada::statistics {
namespace {
bool fail(QString *e, const char *code) { if(e)*e=QString::fromLatin1(code);return false; }
QByteArray hash(const QJsonObject &o) { return QCryptographicHash::hash(QJsonDocument(o).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256); }
QJsonObject sourceJson(const Source &s) {return {{"pointId",s.pointId},{"bindingId",s.bindingId},{"nodeId",s.nodeId},{"channelId",s.channelId},{"valueKind",s.valueKind}};}
}
QString pumpRunId(const Plan &plan, qint64 enabledFromNanos) {
    const QJsonObject identity{{"project", plan.projectId}, {"revision", plan.revisionId},
        {"definition", QString::fromLatin1(plan.sha256.toHex())}, {"from", QString::number(enabledFromNanos)}};
    return QStringLiteral("pump-") + QString::fromLatin1(hash(identity).toHex().left(48));
}
QJsonObject planJson(const Plan &p) {
    QJsonArray devices,sources;
    for(const auto &s:p.sources)sources.append(sourceJson(s));
    for(const auto &d:p.devices)devices.append(QJsonObject{{"equipmentId",d.equipmentId},{"stationId",d.stationId},{"areaId",d.areaId},
        {"name",d.name},{"category",d.category},{"runningPointId",d.runningPointId},{"faultPointId",d.faultPointId},
        {"definitionSha256",QString::fromLatin1(d.definitionSha256.toHex())},{"configuration",equipment::runtimeStatisticsToJson(d.config)}});
    return {{"schemaVersion",1},{"projectId",p.projectId},{"revisionId",p.revisionId},{"devices",devices},{"sources",sources}};
}
bool compilePlan(const equipment::EquipmentDirectory &directory,QString revisionId,
                 const QHash<QString,QVector<Source>> &candidates,Plan *out,QString *error) {
    if(!out||!equipment::isEquipmentIdentifier(revisionId)||!equipment::validateEquipmentDirectory(directory))return fail(error,"STATISTICS_DIRECTORY_INVALID");
    Plan p;p.projectId=directory.projectId;p.revisionId=std::move(revisionId);
    for(const auto &e:directory.equipment){
        if(!e.runtimeStatistics||!e.runtimeStatistics->enabled)continue;
        DevicePlan d;d.equipmentId=e.equipmentId;d.stationId=e.stationId;d.areaId=e.areaId;d.name=e.name;d.category=e.category;d.config=*e.runtimeStatistics;
        QJsonArray frozenSources;
        for(const auto *signal:{&d.config.running,d.config.fault?&*d.config.fault:nullptr}){
            if(!signal)continue;QString point;
            for(const auto &b:e.pointBindings)if(b.slotId==signal->slotId)point=b.pointId;
            QVector<Source> active;for(const auto &s:candidates.value(point))if(s.enabled)active.append(s);
            if(active.size()!=1)return fail(error,"STATISTICS_SOURCE_NOT_UNIQUE");
            const auto &s=active[0];
            if(!s.acquired||s.pointId!=point||s.valueKind!=signal->valueKind
                ||!equipment::isEquipmentIdentifier(s.bindingId)||!equipment::isEquipmentIdentifier(s.nodeId)||!equipment::isEquipmentIdentifier(s.channelId))
                return fail(error,"STATISTICS_SOURCE_INVALID");
            if(!s.capabilityAvailable)return fail(error,"STATISTICS_NODE_UNSUPPORTED");
            if(signal==&d.config.running)d.runningPointId=point;else d.faultPointId=point;
            p.sources.insert(point,s);frozenSources.append(sourceJson(s));
            if(!p.dependentEquipment[point].contains(e.equipmentId))p.dependentEquipment[point].append(e.equipmentId);
            if(p.sources.size()>MaximumStatisticsPoints)return fail(error,"STATISTICS_SOURCE_CAPACITY");
        }
        d.definitionSha256=hash({{"configuration",equipment::runtimeStatisticsToJson(d.config)},{"sources",frozenSources}});
        p.devices.insert(d.equipmentId,std::move(d));
    }
    p.sha256=hash(planJson(p));*out=std::move(p);return true;
}
bool decodePlan(const QJsonObject &o, Plan *out, QString *error) {
    if(!out||o.size()!=5||o["schemaVersion"]!=1||!equipment::isEquipmentIdentifier(o["projectId"].toString())
        ||!equipment::isEquipmentIdentifier(o["revisionId"].toString())||!o["sources"].isArray()||!o["devices"].isArray()
        ||o["sources"].toArray().size()>MaximumStatisticsPoints||o["devices"].toArray().size()>1999)return fail(error,"STATISTICS_PLAN_INVALID");
    Plan p;p.projectId=o["projectId"].toString();p.revisionId=o["revisionId"].toString();
    for(const auto &item:o["sources"].toArray()) {
        const auto v=item.toObject();Source s;
        if(v.size()!=5)return fail(error,"STATISTICS_PLAN_SOURCE_INVALID");
        for(const auto &key:{"pointId","bindingId","nodeId","channelId"})if(!equipment::isEquipmentIdentifier(v[key].toString()))return fail(error,"STATISTICS_PLAN_SOURCE_INVALID");
        s={v["pointId"].toString(),v["bindingId"].toString(),v["nodeId"].toString(),v["channelId"].toString(),v["valueKind"].toString(),true,true,true};
        if(p.sources.contains(s.pointId))return fail(error,"STATISTICS_PLAN_SOURCE_DUPLICATE");p.sources.insert(s.pointId,s);
    }
    QSet<QString> used;
    for(const auto &item:o["devices"].toArray()) {
        const auto v=item.toObject();DevicePlan d;
        if(v.size()!=9||!equipment::decodeRuntimeStatistics(v["configuration"].toObject(),&d.config)||!d.config.enabled)
            return fail(error,"STATISTICS_PLAN_DEVICE_INVALID");
        for(const auto &key:{"equipmentId","stationId","runningPointId"})if(!equipment::isEquipmentIdentifier(v[key].toString()))return fail(error,"STATISTICS_PLAN_DEVICE_INVALID");
        if(!v["areaId"].isString()||(!v["areaId"].toString().isEmpty()&&!equipment::isEquipmentIdentifier(v["areaId"].toString()))
            ||!v["faultPointId"].isString()||!v["name"].isString()||v["name"].toString().isEmpty()||v["name"].toString().size()>256
            ||!v["category"].isString())return fail(error,"STATISTICS_PLAN_DEVICE_INVALID");
        d.equipmentId=v["equipmentId"].toString();d.stationId=v["stationId"].toString();d.areaId=v["areaId"].toString();
        d.name=v["name"].toString();d.category=v["category"].toString();d.runningPointId=v["runningPointId"].toString();d.faultPointId=v["faultPointId"].toString();
        if(p.devices.contains(d.equipmentId)||(!d.config.fault&&!d.faultPointId.isEmpty()))return fail(error,"STATISTICS_PLAN_DEVICE_INVALID");
        QJsonArray sources;
        for(const auto role:{QStringLiteral("running"),QStringLiteral("fault")}) {
            if(role==u"fault"&&!d.config.fault)continue;
            const auto point=role==u"running"?d.runningPointId:d.faultPointId;
            const auto mapping=role==u"running"?d.config.running:*d.config.fault;
            if(!p.sources.contains(point)||p.sources[point].valueKind!=mapping.valueKind)return fail(error,"STATISTICS_PLAN_BINDING_INVALID");
            used.insert(point);sources.append(sourceJson(p.sources[point]));
            if(!p.dependentEquipment[point].contains(d.equipmentId))p.dependentEquipment[point].append(d.equipmentId);
        }
        d.definitionSha256=hash({{"configuration",equipment::runtimeStatisticsToJson(d.config)},{"sources",sources}});
        if(QString::fromLatin1(d.definitionSha256.toHex())!=v["definitionSha256"])return fail(error,"STATISTICS_PLAN_DEFINITION_INVALID");
        p.devices.insert(d.equipmentId,d);
    }
    if(used.size()!=p.sources.size()||planJson(p)!=o)return fail(error,"STATISTICS_PLAN_CANONICAL_INVALID");
    p.sha256=hash(o);*out=std::move(p);return true;
}
} // namespace powercommscada::statistics
