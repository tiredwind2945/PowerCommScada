#include "PumpStatisticsPublicationPrivate.h"
#include "ControlConfigurationStorage.h"
#include "PublicationNodeOwnershipPrivate.h"
#include "powercommscada/integration/forward/RuntimeModelValidator.h"
#include "powercommscada/statistics/StatisticsConsumer.h"

namespace powercommscada::persistence::mysql {
namespace {
DbError unsupported(QString reason) {
    return {DbErrorCode::Conflict, QStringLiteral("设备统计要求单节点 IEC104 水泵的独立启停反馈与单调观测能力"),
        std::move(reason), false};
}
DbError storage() {
    return {DbErrorCode::Unavailable, QStringLiteral("无法读取或保存水泵统计发布证据"),
        QStringLiteral("PUMP_STATISTICS_STORAGE_FAILED"), true};
}
using Inputs = QHash<QString,integration::forward_::PublishedInputBinding>;

bool independentFeedback(const control::ControlTargetSet &controls, const equipment::Equipment &pump,
    QStringView node, const QString &point, const Inputs &inputs, bool active)
{
    const auto feedback = inputs.constFind(point);
    if (feedback == inputs.cend() || !feedback->enabled || feedback->sourceProtocol != u"iec104"
        || feedback->valueKind != u"singlePoint" || (feedback->typeId != 1 && feedback->typeId != 30)) return false;
    bool startSeen = false, stopSeen = false;
    for (const auto &target : controls.targets) {
        if (!target.enabled || target.equipmentId != pump.equipmentId
            || (target.action != control::ControlAction::Start && target.action != control::ControlAction::Stop)) continue;
        const bool start = target.action == control::ControlAction::Start;
        auto &seen = start ? startSeen : stopSeen;
        if (seen || target.configRevision != controls.revisionId || target.nodeId != node
            || target.operation || target.executionMode != u"protocol" || !target.protocolControl || !target.feedback
            || target.feedback->pointId != point || target.feedback->bindingId != feedback->bindingId
            || target.feedback->expectedValue != (start ? active : !active)) return false;
        const auto state = inputs.constFind(target.pointId);
        if (state == inputs.cend() || state->bindingId != target.targetBindingId
            || state->ioa == feedback->ioa || target.protocolControl->ioa == int(feedback->ioa)) return false;
        seen = true;
    }
    return startSeen && stopSeen;
}
}

DbResult<bool> pumpStatisticsRequested(QSqlDatabase &db, QStringView revision) {
    using R = DbResult<bool>;
    QSqlQuery q(db);
    q.prepare("SELECT JSON_CONTAINS(JSON_EXTRACT(CONVERT(directory_json USING utf8mb4),'$.equipment'),"
              "'{\"runtimeStatistics\":{\"enabled\":true}}') FROM project_equipment_directories WHERE revision_id=?");
    q.addBindValue(revision.toString());
    if (!q.exec()) return R::failure(storage());
    if (!q.next()) return q.lastError().isValid() ? R::failure(storage()) : R::success(false);
    if (q.value(0).isNull()) return R::failure(storage());
    return R::success(q.value(0).toBool());
}

DbResult<void> validatePumpPublication(QSqlDatabase &db, const equipment::EquipmentDirectory &directory,
    QStringView revision, const PumpPublicationInput &input)
{
    using R = DbResult<void>;
    const equipment::Equipment *pump = nullptr;
    for (const auto &device : directory.equipment) {
        if (!device.runtimeStatistics || !device.runtimeStatistics->enabled) continue;
        if (pump || input.node.isEmpty() || input.model.isEmpty() || device.runtimeStatistics->fault
            || device.projectTemplate || (device.cardTemplate ? device.cardTemplate->templateId != u"pump"
                : device.category != u"pump"))
            return R::failure(unsupported("EQUIPMENT_STATISTICS_RUNTIME_UNAVAILABLE"));
        pump = &device;
    }
    if (!pump) return R::success();
    const auto &signal = pump->runtimeStatistics->running;
    if (signal.valueKind != u"singlePoint" || signal.activeValues.size() != 1 || signal.inactiveValues.size() != 1
        || !signal.activeValues[0].isBool() || !signal.inactiveValues[0].isBool()
        || signal.activeValues[0] == signal.inactiveValues[0]) return R::failure(unsupported("PUMP_STATISTICS_RUNNING_MAPPING_INVALID"));
    const bool active = signal.activeValues[0].toBool();
    if (pump->cardTemplate) {
        bool matches = false;
        for (const auto &role : pump->cardTemplate->roles)
            if (role.roleId == u"running" && role.slotId == signal.slotId && role.activeValue.value_or(true) == active) matches = true;
        if (!matches) return R::failure(unsupported("PUMP_STATISTICS_RUNNING_ROLE_INVALID"));
    }
    QString point;
    for (const auto &binding : pump->pointBindings)
        if (binding.slotId == signal.slotId) point = binding.pointId;
    const auto owners = authoritativePublicationNodes(db, directory.projectId, revision);
    if (!owners) return R::failure(owners.error());
    if (owners.value() != QSet<QString>{input.node.toString()}) return R::failure(unsupported("PUMP_STATISTICS_NODE_SET_INVALID"));
    Inputs inputs;
    const auto model = QJsonDocument::fromJson(input.model.toByteArray()).object();
    if (model.contains("scadaDerivedInputs") || model.contains("ev8000Outputs") || model.contains("iec61850Resources")
        || !integration::forward_::FrameworkAppRuntimeModelValidator{}.inputBindings(input.model, &inputs)
        || inputs.isEmpty() || inputs.size() > 128) return R::failure(unsupported("PUMP_STATISTICS_ARTIFACT_UNSUPPORTED"));
    for (const auto &source : inputs)
        if (source.sourceProtocol != u"iec104") return R::failure(unsupported("PUMP_STATISTICS_ARTIFACT_UNSUPPORTED"));
    QSqlQuery q(db);
    q.prepare("SELECT targets_json FROM project_control_targets WHERE revision_id=?");
    q.addBindValue(revision.toString());
    if (!q.exec()) return R::failure(storage());
    control::ControlTargetSet controls;
    if (!q.next() || !decodeStoredControlTargets(db,q.value(0).toByteArray(),&controls)
        || controls.projectId != directory.projectId || controls.revisionId != revision
        || !independentFeedback(controls,*pump,input.node,point,inputs,active))
        return R::failure(unsupported("PUMP_STATISTICS_INDEPENDENT_FEEDBACK_REQUIRED"));
    q.finish();
    // Cross-check the logical point's enabled inputs against the exact legacy model.
    q.prepare("SELECT point_type,iec104_inputs FROM logical_points WHERE revision_id=? AND point_id=?");
    q.addBindValue(revision.toString()); q.addBindValue(point);
    if (!q.exec()) return R::failure(storage());
    QVector<project::Iec104InputBinding> engineering;
    if (!q.next() || q.value(0).toString() != u"single_point"
        || !project::decodeIec104InputBindings(q.value(1).toByteArray(),&engineering))
        return R::failure(unsupported("PUMP_STATISTICS_SOURCE_INVALID"));
    const auto source = inputs.value(point);
    int enabled = 0;
    for (const auto &candidate : engineering) {
        if (!candidate.enabled) continue;
        ++enabled;
        if (candidate.bindingId != source.bindingId || candidate.channelId != source.channelId
            || candidate.ioa != source.ioa || candidate.typeId != source.typeId)
            return R::failure(unsupported("PUMP_STATISTICS_SOURCE_MISMATCH"));
    }
    if (enabled != 1) return R::failure(unsupported("PUMP_STATISTICS_SOURCE_NOT_UNIQUE"));
    if (input.frozen) {
        if (!input.negotiatedV2) return R::failure(unsupported("PUMP_STATISTICS_NODE_OBSERVATION_V2_REQUIRED"));
        statistics::Source s{point,source.bindingId,input.node.toString(),source.channelId,source.valueKind,true,true,input.negotiatedV2};
        statistics::Plan plan;
        QString diagnostic;
        if (!statistics::compilePlan(directory,revision.toString(),{{point,{s}}},&plan,&diagnostic)) return R::failure(unsupported(diagnostic));
        *input.frozen = std::move(plan);
    }
    return R::success();
}

DbResult<void> installPublishedPumpRun(QSqlDatabase &db, const statistics::Plan &plan) {
    using R = DbResult<void>;
    QSqlQuery q(db);
    q.prepare("SELECT TIMESTAMPDIFF(MICROSECOND,'1970-01-01 00:00:00',updated_at)*1000 "
              "FROM project_revisions WHERE project_id=? AND revision_id=? AND revision_status='published'");
    q.addBindValue(plan.projectId); q.addBindValue(plan.revisionId);
    if (!q.exec() || !q.next()) return R::failure(storage());
    bool ok = false;
    const auto enabledFrom = q.value(0).toLongLong(&ok);
    if (!ok || enabledFrom <= 0) return R::failure(storage());
    q.finish();
    const QJsonObject checkpoint{{"schemaVersion",1},{"consumer",statistics::StatisticsConsumer(plan,enabledFrom).checkpoint()},{"tails",QJsonObject{}}};
    q.prepare("INSERT INTO equipment_statistics_runs(project_id,run_id,revision_id,plan_sha256,enabled_from_ns,row_version,"
              "plan_bytes,checkpoint_bytes) VALUES(?,?,?,?,?,1,?,?)");
    q.addBindValue(plan.projectId); q.addBindValue(statistics::pumpRunId(plan,enabledFrom)); q.addBindValue(plan.revisionId);
    q.addBindValue(QString::fromLatin1(plan.sha256.toHex())); q.addBindValue(enabledFrom);
    q.addBindValue(QJsonDocument(statistics::planJson(plan)).toJson(QJsonDocument::Compact));
    q.addBindValue(QJsonDocument(checkpoint).toJson(QJsonDocument::Compact));
    return q.exec() ? R::success() : R::failure(storage());
}
}
