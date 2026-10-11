#pragma once

#include <powercomm/app/runtime/pointruntimestore.h>

#include <QJsonObject>
#include <QString>
#include <QStringView>

namespace PowerCommForwarder::Scada {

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
