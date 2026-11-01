#pragma once

#include "powercommscada/integration/forward/ForwardSessionGuard.h"

namespace powercommscada::integration::forward_ {

struct ConfigStateQuery {
    QString requestId, projectId, nodeId, instanceId;
    quint64 sessionEpoch = 0;
};
struct ConfigState {
    ConfigStateQuery query;
    bool committed = false;
    QString publicationId, actualRevision;
    QByteArray modelSha256;
    bool empty = false;
};
class ConfigStateCodec final {
public:
    static bool encodeQuery(const ConfigStateQuery &, QByteArray *);
    static bool decodeState(QByteArrayView, ConfigState *);
    static bool matches(const ConfigStateQuery &, const ConfigStateQuery &);
};

} // namespace powercommscada::integration::forward_
