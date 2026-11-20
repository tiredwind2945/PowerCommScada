#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <optional>

namespace powercommscada::equipment {
struct Equipment;

/// Exact wire values, never coerced through a floating point representation.
struct RuntimeStatisticsSignal {
    QString slotId;
    QString valueKind;
    QJsonArray activeValues;
    QJsonArray inactiveValues;
};
struct RuntimeStatisticsConfig {
    bool enabled = false;
    RuntimeStatisticsSignal running;
    std::optional<RuntimeStatisticsSignal> fault;
};
QJsonObject runtimeStatisticsToJson(const RuntimeStatisticsConfig &);
bool decodeRuntimeStatistics(const QJsonObject &, RuntimeStatisticsConfig *, QString *error = nullptr);
bool validateRuntimeStatistics(const Equipment &, QString *error = nullptr);
/// nullopt means unmapped or a different wire type, not inactive.
std::optional<bool> runtimeStatisticsState(const RuntimeStatisticsSignal &, const QJsonObject &typedValue);
} // namespace powercommscada::equipment
