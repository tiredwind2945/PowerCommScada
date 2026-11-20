#pragma once

#include <QHash>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>
#include <optional>

namespace powercommscada::realtime {

// Project/revision belong to the immutable index. A source is never identified
// by point name alone: a callback from another node must not invalidate it.
struct PointDependencySource {
    QString nodeId;
    QString pointId;
    bool operator==(const PointDependencySource &other) const noexcept
    { return nodeId == other.nodeId && pointId == other.pointId; }
    friend size_t qHash(const PointDependencySource &value, size_t seed = 0) noexcept
    { return qHashMulti(seed, value.nodeId, value.pointId); }
};

struct PointDependencyConsumer {
    QString id;
    QVector<PointDependencySource> sources;
    QStringList dependencies;
};

// No mutation or runtime authorization is exposed. Domains build this from a
// validated published configuration, then keep it for that revision's lifetime.
class PointDependencyIndex final {
public:
    struct Limits {
        qsizetype consumers;
        qsizetype directReferences;
        qsizetype sourcesPerConsumer;
        qsizetype totalResolvedReferences;
        qsizetype depth;
    };
    static std::optional<PointDependencyIndex> build(
        QString projectId, QString revisionId,
        const QVector<PointDependencyConsumer> &, Limits, QString *error = nullptr);

    const QString &projectId() const noexcept { return m_projectId; }
    const QString &revisionId() const noexcept { return m_revisionId; }
    bool contains(QStringView consumer) const;
    QSet<PointDependencySource> sources(QStringView consumer) const;
    QSet<QString> affected(const QSet<PointDependencySource> &) const;

private:
    QString m_projectId, m_revisionId;
    QHash<QString, QSet<PointDependencySource>> m_sources;
    QHash<PointDependencySource, QSet<QString>> m_consumers;
};

} // namespace powercommscada::realtime
