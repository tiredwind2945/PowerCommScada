#include "storagepolicy.h"
#include <cmath>
#include <iterator>

namespace PowerCommForwarder {
namespace {
struct Field { const char *name; int value, minimum, maximum; };
const Field Fields[] = {
    {"revisionCount", 20, 2, 1000},
    {"operationsDays", 30, 1, 3650}, {"operationsCount", 2000, 1, 100000},
    {"auditDays", 90, 1, 3650}, {"auditCount", 10000, 1, 1000000},
    {"importHistoryDays", 90, 1, 3650}, {"importHistoryCount", 2000, 1, 100000},
    {"logsDays", 7, 1, 3650}, {"logsCount", 2000, 1, 2000},
    {"autoMaintenanceIntervalMinutes", 60, 5, 1440},
    {"autoMaintenanceBatchRows", 200, 10, 1000},
    {"lowSpaceWarningMiB", 256, 64, 8192},
};
}
QJsonObject StoragePolicy::defaults() {
    QJsonObject result; for (const auto &field : Fields) result.insert(field.name, field.value);
    result.insert("autoMaintenanceEnabled", false); return result;
}
bool StoragePolicy::validate(const QJsonObject &policy, QString *error) {
    if (policy.size() != int(std::size(Fields)) + 1 || !policy.value("autoMaintenanceEnabled").isBool()) { *error = "存储策略须提供全部字段且不能包含未知字段，自动维护开关须为布尔值。"; return false; }
    for (const auto &field : Fields) {
        const auto value = policy.value(field.name); const double number = value.toDouble(-1);
        if (!value.isDouble() || number < field.minimum || number > field.maximum || number != std::floor(number)) {
            *error = QString("%1 须为 %2～%3 的整数。").arg(field.name).arg(field.minimum).arg(field.maximum); return false;
        }
    }
    return true;
}
} // namespace PowerCommForwarder
