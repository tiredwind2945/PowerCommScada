#pragma once

#include "powercommscada/realtime/PointValue.h"
#include "powercommscada/realtime/PointDependencyIndex.h"
#include <QHash>
#include <QJsonObject>
#include <QStringList>
#include <QVector>
#include <optional>

namespace powercommscada::rules {

enum class CalculationValueType { Boolean, Int64, Float64 };
struct CalculationInput {
    QString pointId, nodeId;
    CalculationValueType valueType = CalculationValueType::Float64;
    QString unit;
    quint64 maxAgeMillis = 0;
};
struct CalculationDefinition {
    QString pointId;
    CalculationValueType valueType = CalculationValueType::Float64;
    QString unit;
    quint64 maxSkewMillis = 0;
    QVector<CalculationInput> inputs;
    QJsonObject expression;
};
struct CalculationConfiguration {
    QString projectId, revisionId;
    QVector<CalculationDefinition> definitions;
};
struct CalculationObservation {
    realtime::TypedValue value;
    realtime::Quality quality;
    QString revisionId, nodeId, streamId;
    quint64 sourceGeneration = 0;
    quint64 sequence = 0;
    qint64 observedMonotonicMillis = -1;
    bool current = false;
    std::optional<realtime::SourceInstant> sourceTime;
    realtime::UtcInstant receivedTime;
    bool snapshotBoundary = false;
};
struct CalculationResult {
    QString pointId, definitionSha256, errorCode;
    std::optional<realtime::TypedValue> value;
    realtime::Quality quality;
    realtime::UtcInstant calculatedAt;
    QStringList dependencies;
    QHash<QString, CalculationObservation> evidence;
    bool succeeded() const { return value.has_value() && errorCode.isEmpty(); }
};

// Immutable validated graph, owned by one configuration generation.
class CalculationPlan final {
    friend class Calculations;
    QString revisionId;
    QVector<CalculationDefinition> ordered;
    QHash<QString, QStringList> dependencies;
    QHash<QString, QString> fingerprints;
    realtime::PointDependencyIndex sourceIndex;
    QHash<QString, QHash<QString, quint64>> maximumAges;
public:
    QStringList dependencyClosure(QStringView pointId) const { return dependencies.value(pointId.toString()); }
    QSet<QString> affectedOutputs(const QSet<realtime::PointDependencySource> &sources) const
    { return sourceIndex.affected(sources); }
};

class Calculations final {
public:
    static constexpr qsizetype MaximumDefinitions = 4096;
    static constexpr qsizetype MaximumInputs = 16;
    static constexpr qsizetype MaximumExpressionNodes = 128;
    static constexpr qsizetype MaximumExpressionDepth = 8;
    static constexpr qsizetype MaximumDependencyDepth = 16;
    static constexpr qsizetype MaximumTransitiveDependencies = 64;
    static constexpr qsizetype MaximumConfigurationBytes = 16 * 1024 * 1024;
    static std::optional<CalculationPlan> prepare(const CalculationConfiguration &, QString *error = nullptr);
    static QHash<QString, CalculationResult> evaluate(const CalculationPlan &,
        const QHash<QString, CalculationObservation> &, qint64 monotonicMillis,
        realtime::UtcInstant calculatedAt);
    // Previous results must belong to this exact immutable plan. Reevaluate
    // changed source closures and elapsed deadlines; retain all other results.
    static QHash<QString, CalculationResult> evaluateIncremental(const CalculationPlan &,
        const QHash<QString, CalculationObservation> &, qint64 monotonicMillis,
        realtime::UtcInstant calculatedAt, QHash<QString, CalculationResult> previous,
        const QSet<realtime::PointDependencySource> &changedSources,
        QSet<QString> *evaluatedOutputs = nullptr);
    static bool decode(QByteArrayView, CalculationConfiguration *, QString *error = nullptr);
    static QByteArray encode(const CalculationConfiguration &);
    static bool validate(const CalculationConfiguration &, QString *error = nullptr);
    static QStringList dependencyClosure(const CalculationConfiguration &, QStringView pointId);
    static QHash<QString, CalculationResult> evaluate(const CalculationConfiguration &,
        const QHash<QString, CalculationObservation> &, qint64 monotonicMillis,
        realtime::UtcInstant calculatedAt);
};

} // namespace powercommscada::rules
