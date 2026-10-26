#pragma once

#include <powercomm/app/runtime/pointruntimestore.h>

#include <QJsonObject>
#include <QString>
#include <QStringView>

namespace PowerCommForwarder::Scada {

// Constructed only after the source's one projection succeeds. Both current
// value streaming and recovery capture may reuse it with their own sequence.
class ProjectedPointObservation final
{
public:
    const PowerComm::App::PointStoreEvent &event() const { return m_event; }
    bool hasUpdate() const { return !m_update.isEmpty(); }
    QJsonObject update(quint64 sequence) const {
        auto result = m_update;
        if (!result.isEmpty()) result.insert(QStringLiteral("sequence"), QString::number(sequence));
        return result;
    }
private:
    friend class ManagedPointSource;
    PowerComm::App::PointStoreEvent m_event;
    QJsonObject m_update;
};

// Pure projection only. The caller owns stream sequencing, buffering and delivery.
class PointObservationProjector final
{
public:
    static bool projectUpdate(const PowerComm::App::PointStoreEvent &event,
                              const PowerComm::App::PointBinding &binding,
                              quint64 streamSequence, QJsonObject *update,
                              QString *error = nullptr);
    static bool projectSoe(const PowerComm::App::PointStoreEvent &event,
                           const PowerComm::App::PointBinding &binding,
                           QStringView eventId, QStringView effectiveConfigRevision,
                           quint64 eventSequence, QJsonObject *projected,
                           QString *error = nullptr);
    static bool projectIec61850Update(const PowerComm::App::PointStoreEvent &event,
                                     const PowerComm::App::PointBinding &binding,
                                     quint64 streamSequence, QJsonObject *update,
                                     QString *error = nullptr);
    static bool projectIec61850Soe(const PowerComm::App::PointStoreEvent &event,
                                  const PowerComm::App::PointBinding &binding,
                                  QStringView eventId, QStringView effectiveConfigRevision,
                                  quint64 eventSequence, QJsonObject *projected,
                                  QString *error = nullptr);
    static bool projectIec104Update(const PowerComm::App::PointStoreEvent &event,
                                    const PowerComm::App::PointBinding &binding,
                                    quint64 streamSequence, QJsonObject *update,
                                    QString *error = nullptr);
    // The caller supplies a stable eventId from its recoverable event queue.
    // Framework/app does not expose a native source event ID or sequence here.
    static bool projectIec104Soe(const PowerComm::App::PointStoreEvent &event,
                                 const PowerComm::App::PointBinding &binding,
                                 QStringView eventId,
                                 QStringView effectiveConfigRevision,
                                 quint64 eventSequence, QJsonObject *projected,
                                 QString *error = nullptr);
};

} // namespace PowerCommForwarder::Scada

Q_DECLARE_METATYPE(PowerCommForwarder::Scada::ProjectedPointObservation)
