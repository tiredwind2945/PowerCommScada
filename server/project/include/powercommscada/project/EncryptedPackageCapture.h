#pragma once

#include "powercommscada/project/PackageManifest.h"
#include <QDeadlineTimer>
#include <QIODevice>
#include <functional>
#include <memory>

namespace powercommscada::project {

struct PackageCaptureLimits {
    PackageLimits package;
    quint32 maximumRecordBytes = 192 * 1024 * 1024;
};

/// Server-owned callbacks. A missing fresh authorization gate fails closed.
struct PackageCaptureControl {
    QDeadlineTimer deadline{30000};
    std::function<bool()> isCancelled;
    std::function<bool(QString *)> authorize;
    std::function<bool(const PackageManifest &, QString *)> validateAuthenticatedManifest;
    QByteArray expectedEncryptedSha256;
    bool check(QString *error = nullptr) const;
};

using AuthenticatedPackageRecordVisitor =
    std::function<bool(QStringView participantId, QByteArrayView payload, QString *error)>;

/// Bounded, non-compressed AES-256-GCM capture. No plaintext staging files.
/// A capture becomes visible only after finish; an existing path is never replaced.
class EncryptedPackageCaptureWriter {
public:
    static std::unique_ptr<EncryptedPackageCaptureWriter> open(
        QStringView path, QByteArrayView key, const PackageParticipantRegistry &registry,
        const PackageCaptureLimits &limits = {}, QString *error = nullptr);
    ~EncryptedPackageCaptureWriter();
    bool append(QStringView participantId, QByteArrayView payload, QString *error = nullptr);
    QVector<PackageEntry> entries() const;
    bool finish(const PackageManifest &manifest, QString *error = nullptr);
private:
    class Impl;
    explicit EncryptedPackageCaptureWriter(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> m_impl;
};

/// Only returns a manifest after authentication, framing, quotas and every
/// participant's count/hash have passed. It never exposes unverified plaintext
/// or installs records into repositories.
class EncryptedPackageCaptureVerifier {
public:
    static bool verify(QStringView path, QByteArrayView key,
        const PackageParticipantRegistry &registry, PackageManifest *manifest,
        const PackageCaptureLimits &limits = {}, QString *error = nullptr);
    /// First authenticates a private immutable ciphertext snapshot in full.
    /// Only then decodes each record and invokes visitor; payload is transient.
    static bool visitAuthenticated(QIODevice &encryptedSource, QByteArrayView key,
        const PackageParticipantRegistry &registry,
        const AuthenticatedPackageRecordVisitor &visitor, PackageManifest *manifest,
        const PackageCaptureControl &control,
        const PackageCaptureLimits &limits = {}, QString *error = nullptr);
};
} // namespace powercommscada::project
