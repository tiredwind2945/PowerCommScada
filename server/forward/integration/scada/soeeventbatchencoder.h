#pragma once

#include <powercomm/app/runtime/pointruntimestore.h>

#include <QByteArray>
#include <QString>
#include <QVector>

namespace PowerCommForwarder::Scada {

struct SoeEventBatchIdentity
{
    QString projectId;
    QString nodeId;
    QString instanceId;
    QString configRevision;
    QString streamId;
};

struct SoeEventInput
{
    PowerComm::App::PointStoreEvent event;
    PowerComm::App::PointBinding binding;
    QString eventId;
    QString effectiveConfigRevision;
    quint64 sequence = 0;
};

// Encodes an already sequenced, recoverable batch. Queue ownership, durable
// event identity and replay phase selection belong to the caller.
class SoeEventBatchEncoder final
{
public:
    static constexpr int MaximumEvents = 1024;
    static constexpr int MaximumMessageBytes = 1024 * 1024;

    static bool encode(const SoeEventBatchIdentity &identity,
                       const QVector<SoeEventInput> &events, int maxBatchBytes,
                       QByteArray *payload, QString *error = nullptr);
};

} // namespace PowerCommForwarder::Scada
