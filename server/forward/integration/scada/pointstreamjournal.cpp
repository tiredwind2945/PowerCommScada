#include "pointstreamjournal.h"

#include "pointobservationprojector.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <limits>
#include <utility>

namespace PowerCommForwarder::Scada {
namespace {

bool fail(QString *error, const QString &reason)
{
    if (error) *error = reason;
    return false;
}

bool validId(const QString &id)
{
    static const QRegularExpression pattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    return pattern.match(id).hasMatch();
}

} // namespace

PointStreamJournal::PointStreamJournal(int pendingCapacity, qsizetype pendingByteCapacity)
    : m_pendingCapacity(std::clamp(pendingCapacity, 1, MaximumPendingUpdates)),
      m_pendingByteCapacity(qMax<qsizetype>(0, pendingByteCapacity))
{
}

bool PointStreamJournal::begin(
    PointSnapshotIdentity identity,
    QHash<QString, PowerComm::App::PointBinding> bindings,
    quint64 lastStoreSequence, QString *error)
{
    using namespace PowerComm::App;
    if (identity.streamId == m_lastStreamId
        || !validId(identity.projectId) || !validId(identity.nodeId)
        || !validId(identity.instanceId) || !validId(identity.configRevision)
        || !validId(identity.streamId) || !validId(identity.snapshotId)
        || bindings.size() > PointSnapshotEncoder::MaximumPoints
        || lastStoreSequence == std::numeric_limits<quint64>::max())
        return fail(error, QStringLiteral("STREAM_CONTEXT_INVALID"));
    QSet<QString> bindingIds;
    for (auto it = bindings.cbegin(); it != bindings.cend(); ++it) {
        const PointBinding &binding = it.value();
        if (it.key() != binding.pointId.value
            || !validId(it.key()) || !validId(binding.id.value)
            || !validId(binding.channelId.value)
            || !binding.enabled || binding.mode != BindingMode::DataInput
            || (!std::holds_alternative<Iec104Address>(binding.address)
                && (!std::holds_alternative<Iec61850Address>(binding.address)
                    || std::get<Iec61850Address>(binding.address).access
                        != Iec61850Access::Observe))
            || bindingIds.contains(binding.id.value))
            return fail(error, QStringLiteral("STREAM_BINDINGS_INVALID"));
        bindingIds.insert(binding.id.value);
    }
    m_identity = std::move(identity);
    m_lastStreamId = m_identity.streamId;
    m_bindings = std::move(bindings);
    m_latest.clear();
    m_snapshotPoints.clear();
    m_catalogDigest.clear(); m_unavailablePoints.clear(); m_channelPoints.clear();
    for (const auto &binding : m_bindings) m_channelPoints[binding.channelId.value].append(binding.pointId.value);
    m_generations.clear();
    m_pending.clear();
    m_previewGroups.clear();
    m_previewedUpdates = 0;
    m_pendingCharges.clear(); m_pendingBytes = 0;
    m_nextStoreSequence = lastStoreSequence + 1;
    m_nextStreamSequence = 1;
    m_previewCount = 0;
    m_state = State::Collecting;
    if (error) error->clear();
    return true;
}

bool PointStreamJournal::resync(const QString &reason, QString *error)
{
    m_state = State::ResyncRequired;
    m_pending.clear();
    m_previewGroups.clear();
    m_previewedUpdates = 0;
    m_pendingCharges.clear(); m_pendingBytes = 0;
    m_previewCount = 0;
    return fail(error, reason);
}

bool PointStreamJournal::seed(
    const QHash<QString, PowerComm::App::PointStoreEvent> &latest,
    QString *error)
{
    if (m_state != State::Collecting || !m_latest.isEmpty()
        || latest.size() > m_bindings.size())
        return fail(error, QStringLiteral("STREAM_SEED_INVALID"));
    QHash<QString, PowerComm::App::PointStoreEvent> accepted;
    QHash<QString, quint64> generations;
    for (auto it = latest.cbegin(); it != latest.cend(); ++it) {
        const auto binding = m_bindings.constFind(it.key());
        if (binding == m_bindings.cend()
            || it.value().current.pointId.value != it.key()
            || !it.value().sequence
            || it.value().sequence >= m_nextStoreSequence)
            return fail(error, QStringLiteral("STREAM_SEED_INVALID"));
        QJsonObject update;
        QString projectionError;
        if (!PointObservationProjector::projectUpdate(
                it.value(), *binding, 1, &update, &projectionError))
            return fail(error, projectionError);
        const auto generation = generations.constFind(binding->id.value);
        if (generation != generations.cend()
            && *generation != it.value().propagation.originGeneration)
            return fail(error, QStringLiteral("SNAPSHOT_SOURCE_GENERATION_MISMATCH"));
        generations.insert(binding->id.value,
                           it.value().propagation.originGeneration);
        accepted.insert(it.key(), it.value());
    }
    m_latest = std::move(accepted);
    m_generations = std::move(generations);
    if (error) error->clear();
    return true;
}

bool PointStreamJournal::observe(const PowerComm::App::PointStoreEvent &event,
                                 QString *error)
{
    return observeImpl(event, nullptr, error);
}

bool PointStreamJournal::observe(const ProjectedPointObservation &observation, QString *error)
{
    return observeImpl(observation.event(), &observation, error);
}

bool PointStreamJournal::observeRouted(const ProjectedPointObservation &observation, QString *error)
{
    return observeImpl(observation.event(), &observation, error, true);
}

bool PointStreamJournal::observeImpl(const PowerComm::App::PointStoreEvent &event,
                                    const ProjectedPointObservation *projected, QString *error, bool routed)
{
    if (m_state != State::Collecting && m_state != State::SnapshotReady)
        return fail(error, QStringLiteral("STREAM_NOT_COLLECTING"));
    if (routed ? event.sequence < m_nextStoreSequence : event.sequence != m_nextStoreSequence)
        return resync(QStringLiteral("STORE_SEQUENCE_GAP"), error);
    if (event.sequence == std::numeric_limits<quint64>::max())
        return resync(QStringLiteral("STORE_SEQUENCE_EXHAUSTED"), error);
    m_nextStoreSequence = event.sequence + 1;

    const QString pointId = event.current.pointId.value;
    const auto binding = m_bindings.constFind(pointId);
    if (binding == m_bindings.cend()) {
        if (error) error->clear();
        return true;
    }
    // A subset snapshot owns a fixed directory. Keep a newly observed point in
    // ManagedPointSource and recapture on a fresh session before sending it.
    if (m_state == State::SnapshotReady && !m_snapshotPoints.contains(pointId))
        return resync(QStringLiteral("SNAPSHOT_POINT_SET_EXPANDED"), error);
    const auto currentGeneration = m_generations.constFind(binding->id.value);
    const bool baseline = !m_catalogDigest.isEmpty() && (m_unavailablePoints.contains(pointId)
        || currentGeneration == m_generations.cend() || *currentGeneration != event.propagation.originGeneration);
    if (currentGeneration != m_generations.cend()
        && event.propagation.originGeneration < *currentGeneration)
        return resync(QStringLiteral("SOURCE_GENERATION_REGRESSION"), error);
    if (m_state == State::SnapshotReady
        && (m_pending.size() >= m_pendingCapacity
            || m_nextStreamSequence == std::numeric_limits<quint64>::max()))
        return resync(QStringLiteral("STREAM_QUEUE_OVERFLOW"), error);

    QJsonObject update;
    QString projectionError;
    if (projected) {
        update = projected->update(m_nextStreamSequence);
        if (update.isEmpty() || update.value("pointId").toString() != binding->pointId.value
            || update.value("bindingId").toString() != binding->id.value
            || update.value("channelId").toString() != binding->channelId.value)
            return resync(QStringLiteral("SOURCE_BINDING_MISMATCH"), error);
    } else if (!PointObservationProjector::projectUpdate(
                   event, *binding, m_nextStreamSequence, &update, &projectionError)) {
        return resync(projectionError, error);
    }
    if (!m_catalogDigest.isEmpty()) {
        update.remove(QStringLiteral("sequence"));
        update = {{QStringLiteral("sequence"), QString::number(m_nextStreamSequence)},
            {QStringLiteral("kind"), baseline ? QStringLiteral("baseline") : QStringLiteral("observation")},
            {QStringLiteral("scopeId"), pointId}, {QStringLiteral("observation"), update}};
        m_unavailablePoints.remove(pointId);
    }
    m_generations.insert(binding->id.value,
                         event.propagation.originGeneration);
    m_latest.insert(pointId, event);
    if (m_state == State::SnapshotReady) {
        const qsizetype charge = m_pendingByteCapacity
            ? QJsonDocument(update).toJson(QJsonDocument::Compact).size() : 0;
        if (m_pendingByteCapacity && charge > m_pendingByteCapacity - m_pendingBytes)
            return resync(QStringLiteral("STREAM_BYTE_OVERFLOW"), error);
        m_pendingBytes += charge;
        m_pendingCharges.enqueue(charge);
        m_pending.enqueue(std::move(update));
        ++m_nextStreamSequence;
    }
    if (error) error->clear();
    return true;
}

bool PointStreamJournal::freezeSnapshot(int maxBatchBytes,
                                        EncodedPointSnapshot *snapshot,
                                        QString *error, bool compactCursor,
                                        QHash<QString, quint64> *frozenGenerations,
                                        bool allowSubset,
                                        const QVector<PowerComm::ForwardWire::PointCoverageBinding> *coverageCatalog,
                                        bool recoveryDisplayOnly)
{
    if (m_state != State::Collecting || !snapshot)
        return fail(error, QStringLiteral("STREAM_NOT_COLLECTING"));
    if (allowSubset && coverageCatalog) return fail(error, QStringLiteral("COVERAGE_SUBSET_NOT_ALLOWED"));
    if (allowSubset && recoveryDisplayOnly)
        return fail(error, QStringLiteral("RECOVERY_DISPLAY_SUBSET_NOT_ALLOWED"));
    if (!allowSubset && !coverageCatalog && m_latest.size() != m_bindings.size())
        return fail(error, QStringLiteral("SNAPSHOT_POINT_SET_INCOMPLETE"));
    QVector<PowerComm::App::PointStoreEvent> observations;
    observations.reserve(m_latest.size());
    for (auto it = m_latest.cbegin(); it != m_latest.cend(); ++it)
        observations.push_back(it.value());
    auto snapshotBindings = m_bindings;
    if (allowSubset) {
        for (auto it = snapshotBindings.begin(); it != snapshotBindings.end();) {
            if (!m_latest.contains(it.key())) it = snapshotBindings.erase(it);
            else ++it;
        }
    }
    if (!PointSnapshotEncoder::encode(m_identity, snapshotBindings, observations,
                                      m_nextStreamSequence, maxBatchBytes,
                                      snapshot, error, compactCursor, coverageCatalog, recoveryDisplayOnly))
        return false;
    if (coverageCatalog) {
        m_catalogDigest = PowerComm::ForwardWire::pointCoverageCatalogDigest(m_identity.projectId,
            m_identity.configRevision, m_identity.nodeId, *coverageCatalog);
        for (auto it = m_bindings.cbegin(); it != m_bindings.cend(); ++it)
            if (!m_latest.contains(it.key())) m_unavailablePoints.insert(it.key());
    }
    m_snapshotPoints.clear();
    for (auto it = snapshotBindings.cbegin(); it != snapshotBindings.cend(); ++it)
        m_snapshotPoints.insert(it.key());
    if (frozenGenerations) *frozenGenerations = m_generations;
    m_state = State::SnapshotReady;
    if (error) error->clear();
    return true;
}

bool PointStreamJournal::advanceLocalInvalidation(quint64 storeSequence, QString *error)
{
    if (m_state != State::Collecting && m_state != State::SnapshotReady)
        return fail(error, QStringLiteral("STREAM_NOT_COLLECTING"));
    if (storeSequence != m_nextStoreSequence || storeSequence == std::numeric_limits<quint64>::max())
        return resync(QStringLiteral("STORE_SEQUENCE_GAP"), error);
    m_nextStoreSequence = storeSequence + 1;
    if (error) error->clear();
    return true;
}

bool PointStreamJournal::invalidateScope(QStringView scopeId, bool channel, QString *error)
{
    if (m_state != State::Collecting && (m_state != State::SnapshotReady || m_catalogDigest.isEmpty()))
        return fail(error, QStringLiteral("COVERAGE_STREAM_NOT_READY"));
    QStringList affected;
    if (channel) affected = m_channelPoints.value(scopeId.toString());
    else if (m_bindings.contains(scopeId.toString())) affected.append(scopeId.toString());
    if (affected.isEmpty()) return resync(QStringLiteral("COVERAGE_SCOPE_UNKNOWN"), error);
    if (m_state == State::Collecting) {
        for (const auto &id : affected) { m_latest.remove(id); m_unavailablePoints.insert(id); }
        if (error) error->clear();
        return true;
    }
    if (m_pending.size() >= m_pendingCapacity || m_nextStreamSequence == std::numeric_limits<quint64>::max())
        return resync(QStringLiteral("STREAM_QUEUE_OVERFLOW"), error);
    const QJsonObject change{{"sequence", QString::number(m_nextStreamSequence)},
        {"kind", channel ? "channelUnavailable" : "pointUnavailable"}, {"scopeId", scopeId.toString()},
        {"reason", channel ? "channelDisconnected" : "sourceUnavailable"}};
    const auto charge = m_pendingByteCapacity ? QJsonDocument(change).toJson(QJsonDocument::Compact).size() : 0;
    if (m_pendingByteCapacity && charge > m_pendingByteCapacity - m_pendingBytes)
        return resync(QStringLiteral("STREAM_BYTE_OVERFLOW"), error);
    for (const auto &id : affected) m_unavailablePoints.insert(id);
    m_pendingBytes += charge; m_pendingCharges.enqueue(charge); m_pending.enqueue(change); ++m_nextStreamSequence;
    if (error) error->clear();
    return true;
}

QByteArray PointStreamJournal::encodeRange(int offset, int count, bool handoff) const
{
    QJsonArray updates;
    for (int i = 0; i < count; ++i) updates.append(m_pending.at(offset + i));
    QJsonObject batch{
        {QStringLiteral("protocolVersion"), QStringLiteral("1")},
        {QStringLiteral("schemaVersion"), 1},
        {QStringLiteral("messageType"), handoff ? QStringLiteral("PointPreviewBatch") : QStringLiteral("PointUpdateBatch")},
        {QStringLiteral("projectId"), m_identity.projectId},
        {QStringLiteral("nodeId"), m_identity.nodeId},
        {QStringLiteral("instanceId"), m_identity.instanceId},
        {QStringLiteral("configRevision"), m_identity.configRevision},
        {QStringLiteral("streamId"), m_identity.streamId},
        {QStringLiteral("updates"), updates}};
    if (!m_catalogDigest.isEmpty()) {
        batch["messageType"] = QStringLiteral("PointDependencyEvidenceBatch");
        batch["catalogSha256"] = QString::fromLatin1(m_catalogDigest.toHex());
        batch.remove("updates"); batch["changes"] = updates;
    }
    return QJsonDocument(batch).toJson(QJsonDocument::Compact);
}

bool PointStreamJournal::previewBatch(int maxBatchBytes, QByteArray *payload,
                                      QString *error, quint64 *lastSequence)
{
    if (lastSequence) *lastSequence = 0;
    if (m_state != State::SnapshotReady || !payload)
        return fail(error, QStringLiteral("STREAM_SNAPSHOT_REQUIRED"));
    m_previewCount = 0;
    if (m_pending.isEmpty())
        return fail(error, QStringLiteral("NO_PENDING_UPDATES"));
    if (maxBatchBytes <= 0
        || maxBatchBytes > PointSnapshotEncoder::MaximumMessageBytes)
        return fail(error, QStringLiteral("BATCH_LIMIT_INVALID"));
    int selected = 0;
    if (m_previewGroups.isEmpty()) {
        selected = fitRange(maxBatchBytes, 0, false, payload);
    } else {
        selected = m_previewGroups.head();
        *payload = encodeRange(0, selected, false);
        if (payload->size() > maxBatchBytes)
            return resync(QStringLiteral("HANDOFF_REPLAY_TOO_LARGE"), error);
    }
    if (!selected)
        return resync(QStringLiteral("POINT_UPDATE_TOO_LARGE"), error);
    if (lastSequence) {
        bool valid = false;
        const auto last = m_pending.at(selected - 1).value(QStringLiteral("sequence"))
                              .toString().toULongLong(&valid);
        if (!valid || !last || last == std::numeric_limits<quint64>::max())
            return resync(QStringLiteral("STREAM_SEQUENCE_INVALID"), error);
        *lastSequence = last;
    }
    m_previewCount = selected;
    if (error) error->clear();
    return true;
}

int PointStreamJournal::fitRange(int maxBatchBytes, int offset, bool handoff, QByteArray *payload) const
{
    const int maximum = std::min(int(m_pending.size()) - offset, MaximumBatchUpdates);
    QByteArray candidate = encodeRange(offset, maximum, handoff);
    int selected = maximum;
    if (candidate.size() > maxBatchBytes) {
        int lower = 1;
        int upper = maximum - 1;
        selected = 0;
        while (lower <= upper) {
            const int middle = lower + (upper - lower) / 2;
            QByteArray trial = encodeRange(offset, middle, handoff);
            if (trial.size() <= maxBatchBytes) {
                selected = middle;
                candidate = std::move(trial);
                lower = middle + 1;
            } else {
                upper = middle - 1;
            }
        }
    }
    if (selected) *payload = std::move(candidate);
    return selected;
}

bool PointStreamJournal::prepareHandoffPreview(int maxBatchBytes, QByteArray *payload, QString *error)
{
    if (!payload || !m_catalogDigest.isEmpty() || m_state != State::SnapshotReady
        || m_previewCount || maxBatchBytes <= 0 || maxBatchBytes > PointSnapshotEncoder::MaximumMessageBytes
        || m_previewGroups.size() >= MaximumHandoffBatches || m_pending.size() <= m_previewedUpdates)
        return fail(error, QStringLiteral("HANDOFF_PREVIEW_INVALID"));
    const int selected = fitRange(maxBatchBytes, m_previewedUpdates, true, payload);
    if (!selected) return fail(error, QStringLiteral("HANDOFF_PREVIEW_TOO_LARGE"));
    m_previewGroups.enqueue(selected);
    m_previewedUpdates += selected;
    if (error) error->clear();
    return true;
}

bool PointStreamJournal::confirmBatch(QString *error)
{
    if (m_state != State::SnapshotReady || m_previewCount <= 0
        || m_previewCount > m_pending.size())
        return fail(error, QStringLiteral("NO_PREVIEWED_BATCH"));
    if (!m_previewGroups.isEmpty())
        m_previewedUpdates -= m_previewGroups.dequeue();
    for (int i = 0; i < m_previewCount; ++i) {
        m_pending.dequeue();
        m_pendingBytes -= m_pendingCharges.dequeue();
    }
    m_previewCount = 0;
    if (error) error->clear();
    return true;
}

} // namespace PowerCommForwarder::Scada
