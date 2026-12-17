#include "powercommscada/project/HistorySelection.h"

#include <QHash>
#include <QSet>

namespace powercommscada::project {
namespace {
bool fail(QStringView message, QString *error)
{
    if (error) *error = message.toString();
    return false;
}
}

bool resolveHistorySelection(QStringView projectId, QStringView revisionId,
                             const QVector<LogicalPoint> &points,
                             const QVector<screens::ScreenSceneRecord> &screens,
                             const QMap<QString, history::HistoryRecordPolicy> &manualPolicies,
                             QMap<QString, SelectedHistoryPoint> *selection,
                             QString *error)
{
    if (!selection || points.size() > 100000 || manualPolicies.size() > history::MaximumHistoryPoints)
        return fail(u"历史选点参数无效或工程点数超过预算", error);
    QMap<QString, QStringList> usage;
    if (!screens::screenPointUsage(screens, projectId, revisionId, &usage, error)) return false;

    QHash<QString, const LogicalPoint *> byId;
    byId.reserve(points.size());
    for (const auto &point : points) {
        if (point.projectId != projectId || point.revisionId != revisionId
            || !screens::isScreenIdentifier(point.pointId) || logicalPointTypeName(point.type).isEmpty()
            || byId.contains(point.pointId))
            return fail(u"历史选点的工程、修订或点位身份无效", error);
        byId.insert(point.pointId, &point);
    }

    QMap<QString, SelectedHistoryPoint> result;
    for (auto it = usage.cbegin(); it != usage.cend(); ++it)
        if (!byId.contains(it.key())) return fail(u"画面引用的历史点不存在", error);
    for (auto it = manualPolicies.cbegin(); it != manualPolicies.cend(); ++it) {
        const auto point = byId.value(it.key(), nullptr);
        if (!point || !history::validateHistoryRecordPolicy(it.value())
            || (point->type != LogicalPointType::Analog && it.value().floatDeadband != 0.0)
            || (point->type == LogicalPointType::Counter
                && it.value().inputSource != history::HistoryInputSource::Realtime))
            return fail(u"人工选择的历史点或策略无效", error);
        auto &selected = result[it.key()];
        selected.policy = it.value();
        selected.screenIds = usage.value(it.key());
        selected.manuallySelected = true;
    }
    if (result.size() > history::MaximumHistoryPoints)
        return fail(QStringLiteral("选择记录历史的点数超过 %1").arg(history::MaximumHistoryPoints), error);
    *selection = std::move(result);
    if (error) error->clear();
    return true;
}

bool addScreenHistoryPoints(QStringView projectId, QStringView revisionId,
                            const QVector<LogicalPoint> &points,
                            const QVector<screens::ScreenSceneRecord> &screens,
                            const QStringList &screenIds,
                            const QMap<QString, history::HistoryRecordPolicy> &manualPolicies,
                            QMap<QString, history::HistoryRecordPolicy> *result, QString *error)
{
    if (!result || screenIds.isEmpty()) return fail(u"请选择需要添加的画面", error);
    QMap<QString, SelectedHistoryPoint> validated;
    if (!resolveHistorySelection(projectId, revisionId, points, screens, manualPolicies, &validated, error))
        return false;
    QSet<QString> requested(screenIds.cbegin(), screenIds.cend());
    for (const auto &screen : screens) requested.remove(screen.screenId);
    if (!requested.isEmpty()) return fail(u"所选画面不存在", error);
    QMap<QString, QStringList> usage;
    if (!screens::screenPointUsage(screens, projectId, revisionId, &usage, error)) return false;
    const QSet<QString> selectedScreens(screenIds.cbegin(), screenIds.cend());
    QHash<QString, LogicalPointType> types;
    for (const auto &point : points) types.insert(point.pointId, point.type);
    auto policies = manualPolicies;
    for (auto it = usage.cbegin(); it != usage.cend(); ++it) {
        bool included = false;
        for (const auto &id : it.value()) included |= selectedScreens.contains(id);
        if (!included || policies.contains(it.key())) continue;
        history::HistoryRecordPolicy policy;
        if (types.value(it.key()) == LogicalPointType::Analog || types.value(it.key()) == LogicalPointType::Counter) {
            policy.onValueChange = false;
            policy.periodicMillis = 60000;
        }
        policies.insert(it.key(), policy);
        if (policies.size() > history::MaximumHistoryPoints)
            return fail(QStringLiteral("选择记录历史的点数超过 %1").arg(history::MaximumHistoryPoints), error);
    }
    *result = std::move(policies);
    if (error) error->clear();
    return true;
}
}  // namespace powercommscada::project
