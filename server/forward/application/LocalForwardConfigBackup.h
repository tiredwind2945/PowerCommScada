#pragma once

#include "../infrastructure/repositories/LocalForwardConfigStore.h"

namespace PowerCommForwarder {

// Pure in-memory codec. Export only a snapshot returned by the store; import
// validates a complete archive but never changes configuration or starts a runtime.
class LocalForwardConfigBackup final {
public:
    static constexpr qsizetype MaximumArchiveBytes = LocalForwardConfigStore::MaximumConfigurationBytes + 4096;
    struct Result {
        QByteArray archive;
        QJsonObject configuration;
        QByteArray sha256;
        QString error;
        bool ok() const { return error.isEmpty(); }
    };
    static Result write(const LocalForwardConfigStore::Snapshot &snapshot);
    static Result read(QByteArrayView archive);
};
}
