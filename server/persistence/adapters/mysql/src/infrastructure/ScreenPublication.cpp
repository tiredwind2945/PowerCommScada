#include "ScreenPublicationPrivate.h"

#include "powercommscada/equipment/EquipmentDirectory.h"
#include "powercommscada/project/LogicalPoint.h"
#include "powercommscada/screens/ScreenComposition.h"
#include "powercommscada/screens/ScreenScene.h"

#include <QDeadlineTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSqlError>
#include <QSqlQuery>

namespace powercommscada::persistence::mysql {
namespace {

using Result = DbResult<void>;

Result invalid(QString code, QString message)
{
    return Result::failure({DbErrorCode::InvalidData,std::move(message),std::move(code),false});
}

Result unavailable()
{
    return Result::failure({DbErrorCode::Unavailable,QStringLiteral("无法读取全站画面或关联点位"),
                            QStringLiteral("SCREEN_PUBLICATION_READ_FAILED"),true});
}

Result timeout()
{
    return Result::failure({DbErrorCode::Timeout,QStringLiteral("全站画面校验超时"),
                            QStringLiteral("SCREEN_PUBLICATION_TIMEOUT"),true});
}

Result checkCollectorPoint(QJsonObject &scene, const QString &id, const QString &node,
                           const QString &type, const QVariant &raw, bool oversized)
{
    // The authoritative state mapping comes from the logical point, never
    // from the scene's display labels. Missing mappings remain unconfirmed.
    QJsonObject semanticJson;
    if (oversized || !raw.isNull()) {
        project::SinglePointStateSemantics semantics;
        if (oversized || !project::decodeSinglePointStateSemantics(raw.toByteArray(),&semantics)
            || (type == u"single_point" && !semantics.openValue.isEmpty())
            || (type == u"double_point" && !((semantics.openValue == u"off" && semantics.closedValue == u"on")
                                           || (semantics.openValue == u"on" && semantics.closedValue == u"off")))
            || (type == u"enumeration" && semantics.openValue.isEmpty())
            || (type != u"single_point" && type != u"double_point" && type != u"enumeration"))
            return invalid("SCREEN_PUBLICATION_POINT_SEMANTICS_INVALID","集电画面的状态点语义无效");
        semanticJson = QJsonDocument::fromJson(project::encodeSinglePointStateSemantics(semantics)).object();
    }
    scene = screens::resolveCollectorPointSemantics(scene,id,semanticJson);
    if (!screens::validateCollectorPointType(scene,id,node,type))
        return invalid("SCREEN_PUBLICATION_POINT_TYPE_INVALID","集电画面绑定与点位类型不匹配");
    return Result::success();
}

Result checkPoints(QSqlDatabase &db, QStringView revisionId, QJsonObject &scene,
                   const screens::ScreenComposition &composition, const QSet<QString> &statePoints,
                   const QDeadlineTimer &deadline)
{
    const auto refs = screens::screenPointReferences(scene);
    if (refs.isEmpty()) return Result::success();
    QJsonArray requested;
    for (const auto &ref : refs)
        requested.append(QJsonObject{{"id",ref.pointId},{"node",ref.nodeId}});

    // One bounded lookup per drawing including auxiliary state bindings.
    // A channel must actually supply this point on the specified node.
    // As in draft persistence, disabled sources still retain their identity.
    QSqlQuery points(db);
    points.prepare(QStringLiteral(
        "SELECT wanted.pid,wanted.nid,p.point_type,"
        "CASE WHEN OCTET_LENGTH(p.state_semantics)<=1024 THEN p.state_semantics END,"
        "OCTET_LENGTH(p.state_semantics)>1024 "
        "FROM JSON_TABLE(?, '$[*]' COLUMNS("
        "pid VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin PATH '$.id',"
        "nid VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin PATH '$.node')) wanted "
        "JOIN logical_points p ON p.revision_id=? AND p.point_id=wanted.pid "
        "WHERE EXISTS (SELECT 1 FROM project_channels c WHERE c.revision_id=p.revision_id "
        "AND c.node_id=wanted.nid AND JSON_CONTAINS(p.iec104_inputs,JSON_OBJECT('channelId',c.channel_id))=1)"));
    points.addBindValue(QString::fromUtf8(QJsonDocument(requested).toJson(QJsonDocument::Compact)));
    points.addBindValue(revisionId.toString());
    if (!points.exec()) return unavailable();
    qsizetype found = 0;
    while (points.next()) {
        if (deadline.hasExpired()) return timeout();
        ++found;
        const auto id = points.value(0).toString(), type = points.value(2).toString();
        if (!composition.acceptsSourceType(id,type)
            || (statePoints.contains(id) && type != u"single_point" && type != u"double_point" && type != u"enumeration"))
            return invalid("SCREEN_PUBLICATION_POINT_TYPE_INVALID","画面状态或电源绑定与点位类型不匹配");
        if (composition.collector) {
            const auto check = checkCollectorPoint(scene,id,points.value(1).toString(),type,
                                                   points.value(3),points.value(4).toBool());
            if (!check) return check;
        }
    }
    if (points.lastError().isValid()) return unavailable();
    if (found != refs.size())
        return invalid("SCREEN_PUBLICATION_POINT_REFERENCE_INVALID","画面绑定点不存在或来源节点已变化，请重新核对");
    return Result::success();
}

} // namespace

DbResult<void> validateScreenPublication(QSqlDatabase &database, QStringView projectId, QStringView revisionId)
{
    QDeadlineTimer deadline(20000);
    QSqlQuery scenes(database);
    scenes.prepare(QStringLiteral("SELECT screen_id,row_version,scene_json FROM project_screen_scenes "
                                  "WHERE revision_id=? ORDER BY screen_id LIMIT 101"));
    scenes.addBindValue(revisionId.toString());
    if (!scenes.exec()) return unavailable();
    screens::ScreenCompositionGraph graph;
    equipment::EquipmentDirectory directory;
    QSet<QString> links;
    qsizetype bytes = 0;
    while (scenes.next()) {
        if (deadline.hasExpired()) return timeout();
        const auto id = scenes.value(0).toString();
        const auto raw = scenes.value(2).toByteArray();
        QJsonObject scene;
        bytes += raw.size();
        if (graph.size() >= screens::MaximumRevisionScreens || bytes > screens::MaximumScreenListBytes
            || !scenes.value(1).toULongLong() || !screens::decodeScreenScene(raw,&scene)
            || scene.value("screenId") != id || scene.value("projectId").toString() != projectId || graph.contains(id))
            return invalid("SCREEN_PUBLICATION_NOT_READY","画面内容、工程归属或版本无效");
        const auto composition = screens::screenComposition(scene);
        graph.insert(id,composition);
        if (screens::screenRequiresEquipmentDirectory(scene)) {
            if (directory.projectId.isEmpty()) {
                QSqlQuery read(database);
                read.prepare(QStringLiteral("SELECT directory_json FROM project_equipment_directories WHERE revision_id=?"));
                read.addBindValue(revisionId.toString());
                if (!read.exec()) return unavailable();
                if (!read.next() || !equipment::decodeEquipmentDirectory(read.value(0).toByteArray(),&directory)
                    || directory.projectId != projectId)
                    return invalid("SCREEN_PUBLICATION_EQUIPMENT_INVALID","画面所需的设备目录不存在或无效");
            }
            if (!screens::validateScreenEquipmentReferences(scene,directory))
                return invalid("SCREEN_PUBLICATION_MODEL_MISMATCH","设备目录与画面引用不一致，请先校验图模并增量更新画面");
        }
        QSet<QString> statePoints, modelMembers;
        for (const auto &item : scene.value("elements").toArray()) {
            const auto element = item.toObject();
            const auto link = element.value("linkScreenId").toString();
            if (!link.isEmpty()) links.insert(link);
            const auto binding = element.value("binding").toObject();
            if (binding.value("property") == "state") statePoints.insert(binding.value("pointId").toString());
            const auto statuses = element.value("statusBindings").toObject();
            for (const auto &status : statuses) statePoints.insert(status.toObject().value("pointId").toString());
            if (element.contains("modelRef")) {
                const auto ref = element.value("modelRef").toObject();
                const auto key = element.value("equipmentId").toString() + '/' + ref.value("role").toString()
                               + '/' + ref.value("slotId").toString();
                if (modelMembers.contains(key))
                    return invalid("SCREEN_PUBLICATION_MODEL_MISMATCH","同一画面里设备模型图元角色重复");
                modelMembers.insert(key);
            }
        }
        const auto points = checkPoints(database,revisionId,scene,composition,statePoints,deadline);
        if (!points) return points;
        if (!screens::collectorPublishReady(scene))
            return invalid("SCREEN_PUBLICATION_NOT_READY","集电画面仍有未关联设备或未确认的分合映射");
    }
    if (scenes.lastError().isValid()) return unavailable();
    scenes.finish();
    if (!screens::validateScreenEmbeddings(graph))
        return invalid("SCREEN_PUBLICATION_EMBED_INVALID","嵌入画面或跨图接线不完整，请核对连接关系与电压");
    for (const auto &target : links)
        if (!graph.contains(target))
            return invalid("SCREEN_PUBLICATION_LINK_INVALID","画面跳转目标不属于当前工程修订");
    if (deadline.hasExpired()) return timeout();
    return Result::success();
}

} // namespace powercommscada::persistence::mysql
