#include "powercommscada/identity/ScopeGraph.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <algorithm>

namespace powercommscada::identity {
namespace {
bool fail(QStringView message, QString *error) {
    if (error) *error = message.toString();
    return false;
}
bool id(QStringView value) {
    static const QRegularExpression pattern(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    return pattern.match(value).hasMatch();
}
bool fields(const QJsonObject &object, std::initializer_list<const char *> names) {
    if (object.size() != qsizetype(names.size())) return false;
    for (auto name : names) if (!object.contains(QLatin1String(name))) return false;
    return true;
}
bool number(const QJsonValue &value, quint64 *result, bool zero = false) {
    if (!value.isString()) return false;
    bool ok = false; *result = value.toString().toULongLong(&ok);
    return ok && (zero || *result) && QString::number(*result) == value.toString();
}
bool duplicateKeys(QByteArrayView bytes) {
    QVector<QSet<QString>> objects;
    for (qsizetype i=0;i<bytes.size();++i) {
        const auto c=bytes[i];
        if(c=='{') objects.push_back({});
        else if(c=='}') { if(objects.isEmpty())return true; objects.pop_back(); }
        else if(c=='"') {
            const auto start=i++; bool escaped=false;
            while(i<bytes.size()) { const auto value=bytes[i]; if(!escaped&&value=='"')break;
                if(!escaped&&value=='\\')escaped=true;else escaped=false;++i; }
            if(i>=bytes.size())return true;
            auto next=i+1; while(next<bytes.size()&&(bytes[next]==' '||bytes[next]=='\n'||bytes[next]=='\r'||bytes[next]=='\t'))++next;
            if(next<bytes.size()&&bytes[next]==':') {
                if(objects.isEmpty())return true;
                auto array=QJsonDocument::fromJson(QByteArray("[")+QByteArray(bytes.data()+start,i-start+1)+QByteArray("]")).array();
                if(array.size()!=1||!array[0].isString()||objects.last().contains(array[0].toString()))return true;
                objects.last().insert(array[0].toString());
            }
        }
    }
    return !objects.isEmpty();
}
struct Index {
    QSet<QString> stations;
    QHash<QString, const ScopeGraphArea *> areas;
    QHash<QString, const ScopeGraphEquipment *> equipment;
    QHash<QString, const ScopeGraphPoint *> points;
};
bool index(const ScopeGraph &graph, Index *out, QString *error) {
    if (!id(graph.projectId) || !id(graph.revisionId) || !graph.graphVersion || !graph.iamVersion
        || graph.stations.size() + graph.areas.size() + graph.equipment.size() > 2000
        || graph.points.size() > 1000000) return fail(u"安全图身份、版本或容量无效", error);
    for (const auto &station : graph.stations) {
        if (!id(station.stationId) || out->stations.contains(station.stationId)) return fail(u"安全图站点无效或重复", error);
        out->stations.insert(station.stationId);
    }
    for (const auto &area : graph.areas) {
        if (!id(area.areaId) || !out->stations.contains(area.stationId) || out->areas.contains(area.areaId))
            return fail(u"安全图区域无效或重复", error);
        out->areas.insert(area.areaId, &area);
    }
    for (const auto &area : graph.areas) {
        QSet<QString> visited; const ScopeGraphArea *current = &area;
        while (current) {
            if (visited.size() >= 8 || visited.contains(current->areaId)) return fail(u"安全图区域循环或深度超限", error);
            visited.insert(current->areaId);
            if (current->parentAreaId.isEmpty()) break;
            current = out->areas.value(current->parentAreaId, nullptr);
            if (!current || current->stationId != area.stationId) return fail(u"安全图区域父级无效", error);
        }
    }
    for (const auto &equipment : graph.equipment) {
        if (!id(equipment.equipmentId) || !out->stations.contains(equipment.stationId)
            || out->equipment.contains(equipment.equipmentId)) return fail(u"安全图设备无效或重复", error);
        if (!equipment.areaId.isEmpty() && (!out->areas.contains(equipment.areaId)
            || out->areas.value(equipment.areaId)->stationId != equipment.stationId))
            return fail(u"安全图设备区域无效", error);
        out->equipment.insert(equipment.equipmentId, &equipment);
    }
    for (const auto &point : graph.points) {
        if (!id(point.pointId) || out->points.contains(point.pointId)) return fail(u"安全图点无效或重复", error);
        bool valid = false;
        switch (point.ownerType) {
        case PointOwnerType::Unassigned: valid = point.ownerId.isEmpty(); break;
        case PointOwnerType::Station: valid = out->stations.contains(point.ownerId); break;
        case PointOwnerType::Area: valid = out->areas.contains(point.ownerId); break;
        case PointOwnerType::Equipment: valid = out->equipment.contains(point.ownerId); break;
        }
        if (!valid) return fail(u"安全图点主归属无效", error);
        out->points.insert(point.pointId, &point);
    }
    return true;
}
}

bool ScopeGraphStamp::operator==(const ScopeGraphStamp &other) const {
    return projectId == other.projectId && revisionId == other.revisionId
        && graphVersion == other.graphVersion && iamVersion == other.iamVersion;
}
QString pointOwnerTypeName(PointOwnerType type) {
    switch (type) {
    case PointOwnerType::Unassigned: return QStringLiteral("unassigned");
    case PointOwnerType::Station: return QStringLiteral("station");
    case PointOwnerType::Area: return QStringLiteral("area");
    case PointOwnerType::Equipment: return QStringLiteral("equipment");
    }
    return {};
}
bool parsePointOwnerType(QStringView value, PointOwnerType *type) {
    if (!type) return false;
    for (auto candidate : {PointOwnerType::Unassigned, PointOwnerType::Station, PointOwnerType::Area, PointOwnerType::Equipment})
        if (value == pointOwnerTypeName(candidate)) { *type = candidate; return true; }
    return false;
}
bool validateScopeGraph(const ScopeGraph &graph, QString *error) {
    Index parsed; return index(graph, &parsed, error);
}
QByteArray encodeScopeGraph(const ScopeGraph &graph) {
    if (!validateScopeGraph(graph)) return {};
    QJsonArray stations, areas, equipment, points;
    auto sortedStations = graph.stations; auto sortedAreas = graph.areas;
    auto sortedEquipment = graph.equipment; auto sortedPoints = graph.points;
    std::sort(sortedStations.begin(), sortedStations.end(), [](const auto &a, const auto &b){return a.stationId < b.stationId;});
    std::sort(sortedAreas.begin(), sortedAreas.end(), [](const auto &a, const auto &b){return a.areaId < b.areaId;});
    std::sort(sortedEquipment.begin(), sortedEquipment.end(), [](const auto &a, const auto &b){return a.equipmentId < b.equipmentId;});
    std::sort(sortedPoints.begin(), sortedPoints.end(), [](const auto &a, const auto &b){return a.pointId < b.pointId;});
    for (const auto &s : sortedStations) stations.append(QJsonObject{{"stationId",s.stationId}});
    for (const auto &a : sortedAreas) areas.append(QJsonObject{{"areaId",a.areaId},{"stationId",a.stationId},{"parentAreaId",a.parentAreaId}});
    for (const auto &e : sortedEquipment) equipment.append(QJsonObject{{"equipmentId",e.equipmentId},{"stationId",e.stationId},{"areaId",e.areaId}});
    const bool compact=sortedPoints.size()>10000;
    for (const auto &p : sortedPoints) { if(compact) {points.append(QJsonArray{p.pointId,pointOwnerTypeName(p.ownerType),p.ownerId,p.tombstone});continue;} points.append(QJsonObject{{"pointId",p.pointId},{"ownerType",pointOwnerTypeName(p.ownerType)},{"ownerId",p.ownerId},{"tombstone",p.tombstone}});}
    auto object = QJsonObject{{"schemaVersion",compact?"2":"1"},{"projectId",graph.projectId},{"revisionId",graph.revisionId},
        {"graphVersion",QString::number(graph.graphVersion)},{"directoryRowVersion",QString::number(graph.directoryRowVersion)},
        {"assignmentRowVersion",QString::number(graph.assignmentRowVersion)},{"iamVersion",QString::number(graph.iamVersion)},
        {"stations",stations},{"areas",areas},{"equipment",equipment},{"points",points}};
    auto encoded = QJsonDocument(object).toJson(QJsonDocument::Compact);
    if (encoded.size() > 8 * 1024 * 1024 && compact) {
        QJsonArray owners, rows; QHash<QString, int> ownerIndices;
        for (const auto &point : sortedPoints) {
            const auto type = pointOwnerTypeName(point.ownerType);
            const auto key = type + QChar('/') + point.ownerId;
            auto found = ownerIndices.constFind(key);
            int owner = found == ownerIndices.cend() ? owners.size() : found.value();
            if (found == ownerIndices.cend()) {
                ownerIndices.insert(key, owner); owners.append(QJsonArray{type, point.ownerId});
            }
            rows.append(QJsonArray{point.pointId, owner, point.tombstone});
        }
        object["schemaVersion"]="3";object["owners"]=owners;object["points"]=rows;
        encoded=QJsonDocument(object).toJson(QJsonDocument::Compact);
    }
    return encoded.size() <= MaximumScopeGraphBytes ? encoded : QByteArray{};
}
bool decodeScopeGraph(QByteArrayView bytes, ScopeGraph *graph, QString *error) {
    if (!graph || bytes.isEmpty() || bytes.size() > MaximumScopeGraphBytes) return fail(u"安全图载荷为空或超限", error);
    QJsonParseError parseError; const auto document = QJsonDocument::fromJson(bytes.toByteArray(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject() || duplicateKeys(bytes)) return fail(u"安全图JSON无效或字段重复",error);
    const auto o = document.object(); ScopeGraph result;
    const bool dictionary=o.value("schemaVersion")==QJsonValue("3");
    auto header=o;if(dictionary)header.remove("owners");
    if (!fields(header,{"schemaVersion","projectId","revisionId","graphVersion","directoryRowVersion","assignmentRowVersion","iamVersion","stations","areas","equipment","points"})
        || (!dictionary && o.value("schemaVersion") != QJsonValue(QStringLiteral("1")) && o.value("schemaVersion") != QJsonValue(QStringLiteral("2"))) || !o.value("projectId").isString() || !o.value("revisionId").isString()
        || !number(o.value("graphVersion"),&result.graphVersion) || !number(o.value("iamVersion"),&result.iamVersion)
        || !number(o.value("directoryRowVersion"),&result.directoryRowVersion,true)
        || !number(o.value("assignmentRowVersion"),&result.assignmentRowVersion,true)) return fail(u"安全图字段或版本无效",error);
    result.projectId = o.value("projectId").toString(); result.revisionId = o.value("revisionId").toString();
    for (auto key : {"stations","areas","equipment","points"}) if (!o.value(QLatin1String(key)).isArray()) return fail(u"安全图集合无效",error);
    for (const auto &v : o.value("stations").toArray()) {
        const auto s = v.toObject(); if (!v.isObject() || !fields(s,{"stationId"}) || !s.value("stationId").isString()) return fail(u"安全图站点字段无效",error);
        result.stations.push_back({s.value("stationId").toString()});
    }
    for (const auto &v : o.value("areas").toArray()) {
        const auto a = v.toObject(); if (!v.isObject() || !fields(a,{"areaId","stationId","parentAreaId"}) || !a.value("areaId").isString() || !a.value("stationId").isString() || !a.value("parentAreaId").isString()) return fail(u"安全图区域字段无效",error);
        result.areas.push_back({a.value("areaId").toString(),a.value("stationId").toString(),a.value("parentAreaId").toString()});
    }
    for (const auto &v : o.value("equipment").toArray()) {
        const auto e = v.toObject(); if (!v.isObject() || !fields(e,{"equipmentId","stationId","areaId"}) || !e.value("equipmentId").isString() || !e.value("stationId").isString() || !e.value("areaId").isString()) return fail(u"安全图设备字段无效",error);
        result.equipment.push_back({e.value("equipmentId").toString(),e.value("stationId").toString(),e.value("areaId").toString()});
    }
    QVector<ScopeGraphPoint> owners;QSet<QString> ownerKeys;QSet<int> usedOwners;
    if(dictionary) {
        if(!o.value("owners").isArray()||o.value("owners").toArray().size()>2001)return fail(u"安全图主归属字典无效",error);
        for(const auto &v:o.value("owners").toArray()) {
            const auto row=v.toArray();ScopeGraphPoint owner;
            if(!v.isArray()||row.size()!=2||!row[0].isString()||!row[1].isString()
                ||!parsePointOwnerType(row[0].toString(),&owner.ownerType))return fail(u"安全图主归属字典项无效",error);
            owner.ownerId=row[1].toString();const auto key=row[0].toString()+QChar('/')+owner.ownerId;
            if(ownerKeys.contains(key))return fail(u"安全图主归属字典重复",error);
            ownerKeys.insert(key);owners.append(owner);
        }
    }
    for (const auto &v : o.value("points").toArray()) {
        if(dictionary) {
            const auto row=v.toArray();
            if(!v.isArray()||row.size()!=3||!row[0].isString()||!row[1].isDouble()||!row[2].isBool())return fail(u"安全图字典点字段无效",error);
            const int owner=row[1].toInt(-1);
            if(owner<0||owner>=owners.size()||row[1].toDouble()!=owner)return fail(u"安全图主归属索引无效",error);
            auto point=owners[owner];point.pointId=row[0].toString();point.tombstone=row[2].toBool();
            usedOwners.insert(owner);result.points.append(point);continue;
        }
        if(o.value("schemaVersion")==QJsonValue("2")) {
            const auto a=v.toArray();ScopeGraphPoint point;
            if(!v.isArray()||a.size()!=4||!a[0].isString()||!a[1].isString()||!a[2].isString()||!a[3].isBool()
                ||!parsePointOwnerType(a[1].toString(),&point.ownerType))return fail(u"安全图紧凑点字段无效",error);
            point.pointId=a[0].toString();point.ownerId=a[2].toString();point.tombstone=a[3].toBool();result.points.append(point);continue;
        }
        const auto p = v.toObject(); ScopeGraphPoint point;
        if (!v.isObject() || !fields(p,{"pointId","ownerType","ownerId","tombstone"}) || !p.value("pointId").isString() || !p.value("ownerType").isString() || !p.value("ownerId").isString() || !p.value("tombstone").isBool()
            || !parsePointOwnerType(p.value("ownerType").toString(),&point.ownerType)) return fail(u"安全图点字段无效",error);
        point.pointId = p.value("pointId").toString(); point.ownerId = p.value("ownerId").toString(); point.tombstone = p.value("tombstone").toBool(); result.points.push_back(point);
    }
    if (dictionary && usedOwners.size()!=owners.size())return fail(u"安全图包含未引用主归属",error);
    if (!validateScopeGraph(result,error)) return false;
    *graph = std::move(result); return true;
}
bool scopeGraphContains(const ScopeGraph &graph, ScopeType type, QStringView resourceId, bool allowTombstone) {
    Index parsed; if (!index(graph,&parsed,nullptr)) return false;
    switch (type) {
    case ScopeType::Project: return graph.projectId == resourceId;
    case ScopeType::Station: return parsed.stations.contains(resourceId.toString());
    case ScopeType::Area: return parsed.areas.contains(resourceId.toString());
    case ScopeType::Equipment: return parsed.equipment.contains(resourceId.toString());
    case ScopeType::Point: { const auto point = parsed.points.value(resourceId.toString(),nullptr); return point && (allowTombstone || !point->tombstone); }
    }
    return false;
}
namespace {
std::optional<ResourceContext> resolveIndexed(const ScopeGraph &graph, const Index &parsed, ScopeType type, QStringView resourceId) {
    ResourceContext resource; resource.projectId = graph.projectId; resource.graphVersion = graph.graphVersion; resource.iamVersion = graph.iamVersion;
    if (type == ScopeType::Project) return resourceId == graph.projectId ? std::optional<ResourceContext>{resource} : std::nullopt;
    resource.scopeIds.insert(type, resourceId.toString());
    QString stationId, areaId, equipmentId;
    if (type == ScopeType::Point) {
        const auto point = parsed.points.value(resourceId.toString(),nullptr); if (!point) return std::nullopt;
        switch (point->ownerType) {
        case PointOwnerType::Unassigned: return resource;
        case PointOwnerType::Station: stationId = point->ownerId; break;
        case PointOwnerType::Area: areaId = point->ownerId; break;
        case PointOwnerType::Equipment: equipmentId = point->ownerId; break;
        }
    } else if (type == ScopeType::Equipment) equipmentId = resourceId.toString();
    else if (type == ScopeType::Area) areaId = resourceId.toString();
    else if (type == ScopeType::Station) stationId = resourceId.toString();
    if (!equipmentId.isEmpty()) {
        const auto equipment = parsed.equipment.value(equipmentId,nullptr); if (!equipment) return std::nullopt;
        if (type != ScopeType::Equipment) resource.trustedAncestorIds[ScopeType::Equipment].insert(equipmentId);
        stationId = equipment->stationId; areaId = equipment->areaId;
    }
    while (!areaId.isEmpty()) {
        const auto area = parsed.areas.value(areaId,nullptr); if (!area) return std::nullopt;
        if (type != ScopeType::Area || areaId != resourceId) resource.trustedAncestorIds[ScopeType::Area].insert(areaId);
        stationId = area->stationId; areaId = area->parentAreaId;
    }
    if (!parsed.stations.contains(stationId)) return std::nullopt;
    if (type != ScopeType::Station) resource.trustedAncestorIds[ScopeType::Station].insert(stationId);
    return resource;
}
} // namespace

struct CompiledScopeGraph::Impl { ScopeGraph graph; Index index; };

std::shared_ptr<const CompiledScopeGraph> compileScopeGraph(const ScopeGraph &graph, QString *error) {
    auto impl=std::make_shared<CompiledScopeGraph::Impl>(); impl->graph=graph;
    if (!index(impl->graph,&impl->index,error)) return {};
    return std::shared_ptr<const CompiledScopeGraph>(new CompiledScopeGraph(std::move(impl)));
}
std::optional<ResourceContext> CompiledScopeGraph::resolve(ScopeType type, QStringView resourceId) const {
    return resolveIndexed(m_impl->graph,m_impl->index,type,resourceId);
}
bool CompiledScopeGraph::contains(ScopeType type, QStringView resourceId, bool allowTombstone) const {
    const auto key=resourceId.toString();
    switch(type) {
    case ScopeType::Project: return m_impl->graph.projectId==resourceId;
    case ScopeType::Station: return m_impl->index.stations.contains(key);
    case ScopeType::Area: return m_impl->index.areas.contains(key);
    case ScopeType::Equipment: return m_impl->index.equipment.contains(key);
    case ScopeType::Point: {const auto point=m_impl->index.points.value(key,nullptr);return point&&(allowTombstone||!point->tombstone);}
    }
    return false;
}
ScopeGraphStamp CompiledScopeGraph::stamp() const {
    const auto &g=m_impl->graph; return {g.projectId,g.revisionId,g.graphVersion,g.iamVersion};
}
std::optional<ResourceContext> resolveScopeGraphResource(const ScopeGraph &graph, ScopeType type, QStringView resourceId) {
    Index parsed; if (!index(graph,&parsed,nullptr)) return std::nullopt;
    return resolveIndexed(graph,parsed,type,resourceId);
}
} // namespace powercommscada::identity
