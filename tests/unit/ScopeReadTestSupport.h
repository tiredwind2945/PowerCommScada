#pragma once
#include "powercommscada/app/ScopeReadAccess.h"
#include <QMutex>
#include <QMutexLocker>

namespace scope_read_test {
using namespace powercommscada;
inline identity::RoleBinding descendant(identity::RoleBinding value) {
    value.scopeMatchPolicy = identity::ScopeMatchPolicy::DescendantReadV1;
    return value;
}

class Resolver final : public identity::IResourceScopeResolver,
                       public std::enable_shared_from_this<Resolver> {
public:
    Resolver() {
        graph.projectId = "project-1"; graph.revisionId = "security-current";
        graph.graphVersion = graph.directoryRowVersion = graph.assignmentRowVersion = graph.iamVersion = 1;
        graph.stations = {{"station-1"}, {"station-2"}};
        graph.areas = {{"area-parent", "station-1", {}}, {"area-1", "station-1", "area-parent"},
                       {"area-2", "station-2", {}}};
        graph.equipment = {{"equipment-1", "station-1", "area-1"}, {"equipment-2", "station-2", "area-2"}};
        for (const auto &id : {"point-1", "point-2", "point-3"})
            graph.points.append({QString::fromLatin1(id), identity::PointOwnerType::Equipment, "equipment-1", false});
    }
    std::optional<identity::ResourceContext> resolve(QStringView project,
        identity::ScopeType type, QStringView id) const override {
        QMutexLocker lock(&mutex);
        if (!available || project != graph.projectId) return {};
        return identity::resolveScopeGraphResource(graph, type, id);
    }
    std::optional<identity::ScopeGraphStamp> currentStamp(QStringView project) const override {
        QMutexLocker lock(&mutex);
        if (!available || project != graph.projectId) return {};
        return stamp();
    }
    bool stillCurrent(const identity::ScopeGraphStamp &value) const override {
        QMutexLocker lock(&mutex); return available && value == stamp();
    }
    void movePoint(QStringView point, QString owner, bool tombstone = false) {
        QMutexLocker lock(&mutex);
        for (auto &record : graph.points) if (record.pointId == point) {
            record.ownerId = std::move(owner); record.tombstone = tombstone;
        }
        ++graph.graphVersion;
    }
    void revoke() { QMutexLocker lock(&mutex); authorized = false; }
    void close() { QMutexLocker lock(&mutex); available = false; }
    app::ScopeReadAccess access() {
        auto self = shared_from_this();
        return {self, [self](const identity::CurrentSessionResult &session,
                            const QVector<identity::ScopeGraphStamp> &stamps) -> transport::OutboundGuard {
            if (!session.succeeded()) return {};
            return [self, stamps](const std::function<void()> &enqueue) {
                QMutexLocker lock(&self->mutex);
                if (!self->available || !self->authorized) return false;
                for (const auto &old : stamps) if (!(old == self->stamp())) return false;
                enqueue();
                return true;
            };
        }, [self](QStringView project) {
            QMutexLocker lock(&self->mutex); QStringList ids;
            if (self->available && project == self->graph.projectId)
                for (const auto &device : self->graph.equipment) ids.append(device.equipmentId);
            return ids;
        }};
    }
private:
    identity::ScopeGraphStamp stamp() const {
        return {graph.projectId, graph.revisionId, graph.graphVersion, graph.iamVersion};
    }
    mutable QMutex mutex;
    identity::ScopeGraph graph;
    bool available = true;
    bool authorized = true;
};
} // namespace scope_read_test
