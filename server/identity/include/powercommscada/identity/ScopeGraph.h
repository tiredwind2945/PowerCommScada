#pragma once

#include "powercommscada/identity/Authorization.h"

#include <QByteArray>
#include <QByteArrayView>
#include <optional>
#include <memory>
#include <utility>

namespace powercommscada::identity {

inline constexpr qsizetype MaximumScopeGraphBytes = 32 * 1024 * 1024;

struct ScopeGraphStation { QString stationId; };
struct ScopeGraphArea { QString areaId; QString stationId; QString parentAreaId; };
struct ScopeGraphEquipment { QString equipmentId; QString stationId; QString areaId; };
enum class PointOwnerType { Unassigned, Station, Area, Equipment };
struct ScopeGraphPoint {
    QString pointId;
    PointOwnerType ownerType = PointOwnerType::Unassigned;
    QString ownerId;
    bool tombstone = false;
};

struct ScopeGraph {
    QString projectId;
    QString revisionId;
    quint64 graphVersion = 0;
    quint64 directoryRowVersion = 0;
    quint64 assignmentRowVersion = 0;
    quint64 iamVersion = 0;
    QVector<ScopeGraphStation> stations;
    QVector<ScopeGraphArea> areas;
    QVector<ScopeGraphEquipment> equipment;
    QVector<ScopeGraphPoint> points;
};

struct ScopeGraphStamp {
    QString projectId;
    QString revisionId;
    quint64 graphVersion = 0;
    quint64 iamVersion = 0;
    bool operator==(const ScopeGraphStamp &other) const;
    bool operator!=(const ScopeGraphStamp &other) const { return !(*this == other); }
};

QString pointOwnerTypeName(PointOwnerType type);
bool parsePointOwnerType(QStringView value, PointOwnerType *type);
bool validateScopeGraph(const ScopeGraph &graph, QString *error = nullptr);
QByteArray encodeScopeGraph(const ScopeGraph &graph);
bool decodeScopeGraph(QByteArrayView bytes, ScopeGraph *graph, QString *error = nullptr);
std::optional<ResourceContext> resolveScopeGraphResource(
    const ScopeGraph &graph, ScopeType type, QStringView resourceId);
bool scopeGraphContains(const ScopeGraph &graph, ScopeType type,
                        QStringView resourceId, bool allowTombstone = false);

/// Validate/index once at installation. Point resolution is bounded by the
/// ancestor depth and does not scan the other points in the engineering model.
class CompiledScopeGraph final {
public:
    std::optional<ResourceContext> resolve(ScopeType type, QStringView resourceId) const;
    bool contains(ScopeType type, QStringView resourceId, bool allowTombstone = false) const;
    ScopeGraphStamp stamp() const;
private:
    struct Impl;
    explicit CompiledScopeGraph(std::shared_ptr<const Impl> impl) : m_impl(std::move(impl)) {}
    std::shared_ptr<const Impl> m_impl;
    friend std::shared_ptr<const CompiledScopeGraph> compileScopeGraph(const ScopeGraph &, QString *);
};
std::shared_ptr<const CompiledScopeGraph> compileScopeGraph(const ScopeGraph &graph, QString *error = nullptr);

/// Implementations expose a thread-safe immutable committed view. A closed or
/// unavailable project returns nullopt; it never falls back to caller ancestors.
class IResourceScopeResolver {
public:
    virtual ~IResourceScopeResolver() = default;
    virtual std::optional<ResourceContext> resolve(
        QStringView projectId, ScopeType type, QStringView resourceId) const = 0;
    virtual std::optional<ScopeGraphStamp> currentStamp(QStringView projectId) const = 0;
    virtual bool stillCurrent(const ScopeGraphStamp &stamp) const = 0;
};

} // namespace powercommscada::identity
