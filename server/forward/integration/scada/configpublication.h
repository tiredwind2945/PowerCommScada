#pragma once

#include "forwardhandshake.h"

#include <QByteArray>
#include <QByteArrayView>
#include <QSet>
#include <QString>

namespace PowerCommForwarder::Scada {

struct ConfigContext
{
    QString projectId;
    QString nodeId;
    QString instanceId;
    quint64 sessionEpoch = 0;
    QString publicationId;
    QString configRevision;
    QByteArray modelSha256;
};

struct PrepareConfig
{
    ConfigContext context;
    QString expectedActualRevision;
    QString initiatedBy;
    QSet<QString> requiredCapabilities;
    QByteArray projectModelJson;
};

struct ActivateConfig
{
    ConfigContext context;
};

enum class ConfigPhase { Prepared, Applied, Rejected, Failed, ActualUnknown };

struct ConfigResult
{
    ConfigContext context;
    ConfigPhase phase = ConfigPhase::Rejected;
    QString actualRevision;
    QString errorCode;
};

class ConfigPublicationCodec final
{
public:
    static constexpr qsizetype MaximumModelBytes = 256 * 1024 * 1024;
    static constexpr qsizetype MaximumPrepareBytes = 384 * 1024 * 1024;
    static constexpr qsizetype MaximumSmallMessageBytes = 4096;

    static bool decodePrepare(QByteArrayView payload, PrepareConfig *request,
                              QString *error = nullptr);
    static bool decodeActivate(QByteArrayView payload, ActivateConfig *request,
                               QString *error = nullptr);
    static bool encodeResult(const ConfigResult &result, QByteArray *payload,
                             QString *error = nullptr);
    static bool matchesWelcome(const ConfigContext &context,
                               const ForwardWelcome &trustedWelcome);
    static bool samePublication(const ConfigContext &left,
                                const ConfigContext &right);
};

} // namespace PowerCommForwarder::Scada
