#include "powercommscada/realtime/PointDependencyIndex.h"

#include <QRegularExpression>
#include <functional>

namespace powercommscada::realtime {
namespace {
bool identifier(QStringView value)
{
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._:-]{0,63}\\z"));
    return pattern.matchView(value).hasMatch();
}
}

std::optional<PointDependencyIndex> PointDependencyIndex::build(
    QString project, QString revision, const QVector<PointDependencyConsumer> &input,
    Limits limits, QString *error)
{
    const auto reject = [&](const char *reason) -> std::optional<PointDependencyIndex> {
        if (error) *error = QString::fromLatin1(reason);
        return {};
    };
    // Hard ceilings bound even an incorrectly configured caller. Domain limits
    // must still be supplied explicitly (this does not increase any domain cap).
    if (!identifier(project) || !identifier(revision)
        || limits.consumers < 1 || limits.consumers > 16384
        || limits.directReferences < 1 || limits.directReferences > 1048576
        || limits.sourcesPerConsumer < 1 || limits.sourcesPerConsumer > 200000
        || limits.totalResolvedReferences < 1 || limits.totalResolvedReferences > 1048576
        || limits.depth < 1 || limits.depth > 64 || input.size() > limits.consumers)
        return reject("DEPENDENCY_INDEX_LIMIT");

    QHash<QString, qsizetype> positions;
    qsizetype references = 0;
    for (qsizetype i = 0; i < input.size(); ++i) {
        const auto &consumer = input[i];
        if (!identifier(consumer.id) || positions.contains(consumer.id))
            return reject("DEPENDENCY_CONSUMER_INVALID");
        if (consumer.sources.size() > limits.directReferences - references)
            return reject("DEPENDENCY_INDEX_LIMIT");
        references += consumer.sources.size();
        if (consumer.dependencies.size() > limits.directReferences - references)
            return reject("DEPENDENCY_INDEX_LIMIT");
        references += consumer.dependencies.size();
        for (const auto &source : consumer.sources)
            if (!identifier(source.nodeId) || !identifier(source.pointId))
                return reject("DEPENDENCY_SOURCE_INVALID");
        positions.insert(consumer.id, i);
    }

    PointDependencyIndex result;
    result.m_projectId = std::move(project);
    result.m_revisionId = std::move(revision);
    QVector<int> state(input.size(), 0);
    QVector<qsizetype> heights(input.size(), 0);
    qsizetype resolved = 0;
    QString reason;
    std::function<bool(qsizetype, qsizetype)> visit = [&](qsizetype index, qsizetype depth) {
        if (depth > limits.depth) { reason = "DEPENDENCY_DEPTH_LIMIT"; return false; }
        if (state[index] == 1) { reason = "DEPENDENCY_CYCLE"; return false; }
        if (state[index] == 2) {
            if (heights[index] > limits.depth - depth + 1) {
                reason = "DEPENDENCY_DEPTH_LIMIT"; return false;
            }
            return true;
        }
        state[index] = 1;
        const auto &consumer = input[index];
        QSet<PointDependencySource> sources;
        const auto include = [&](const PointDependencySource &source) {
            if (!sources.contains(source)) {
                if (sources.size() >= limits.sourcesPerConsumer) return false;
                sources.insert(source);
            }
            return true;
        };
        for (const auto &source : consumer.sources)
            if (!include(source)) { reason = "DEPENDENCY_CLOSURE_LIMIT"; return false; }
        qsizetype height = 1;
        for (const auto &dependency : consumer.dependencies) {
            const auto found = positions.constFind(dependency);
            if (found == positions.cend()) { reason = "DEPENDENCY_REFERENCE_MISSING"; return false; }
            if (!visit(*found, depth + 1)) return false;
            height = qMax(height, heights[*found] + 1);
            for (const auto &source : result.m_sources.value(dependency))
                if (!include(source)) { reason = "DEPENDENCY_CLOSURE_LIMIT"; return false; }
        }
        if (sources.size() > limits.totalResolvedReferences - resolved) {
            reason = "DEPENDENCY_INDEX_LIMIT"; return false;
        }
        resolved += sources.size();
        result.m_sources.insert(consumer.id, sources);
        for (const auto &source : sources) result.m_consumers[source].insert(consumer.id);
        heights[index] = height;
        state[index] = 2;
        return true;
    };
    for (qsizetype i = 0; i < input.size(); ++i)
        if (!visit(i, 1)) { if (error) *error = reason; return {}; }
    if (error) error->clear();
    return result;
}

bool PointDependencyIndex::contains(QStringView consumer) const
{ return m_sources.contains(consumer.toString()); }

QSet<PointDependencySource> PointDependencyIndex::sources(QStringView consumer) const
{ return m_sources.value(consumer.toString()); }

QSet<QString> PointDependencyIndex::affected(const QSet<PointDependencySource> &sources) const
{
    QSet<QString> result;
    for (const auto &source : sources) {
        const auto found = m_consumers.constFind(source);
        if (found != m_consumers.cend()) result.unite(*found);
    }
    return result;
}

} // namespace powercommscada::realtime
