#pragma once

#include "powercommscada/project/ForwardBackupInventory.h"
#include <QDeadlineTimer>
#include <QIODevice>
#include <functional>

namespace powercommscada::project {

// Internal plaintext capture inside the ZIP. SHA-256 detects accidental
// corruption; it does not authenticate the source.
struct ForwardConfigurationCaptureMetadata {
    QString packageId, producerVersion, sourceDeploymentId, sourceIdentityDomainId;
    QString authzVersion;
    QDateTime snapshotTimeUtc;
};
struct ForwardConfigurationCaptureControl {
    QDeadlineTimer deadline{30000};
    std::function<bool()> isCancelled;
    std::function<bool(QString *)> authorize;
    bool auxiliary = false;
    bool check(QString *error = nullptr) const;
};

// Private plaintext file; existing destinations are never replaced. The caller
// must establish snapshot completeness and current authorization.
bool writeForwardConfigurationCapture(QStringView path, const ForwardBackupInventory &,
    const ForwardConfigurationCaptureMetadata &, const ForwardConfigurationCaptureControl &,
    QString *error = nullptr);

// Returns no records until file length, digest, structure and domain checks
// succeed. This does not authenticate, install or publish a configuration.
bool readForwardConfigurationCapture(QIODevice &source, const ForwardConfigurationCaptureControl &,
    ForwardBackupInventory *out, QString *error = nullptr);
} // namespace powercommscada::project
