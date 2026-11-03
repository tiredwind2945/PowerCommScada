#pragma once
#include <powercomm/forwardwire/RuntimeBundle.h>
#include <powercomm/forwardmodel/RuntimeBundleModel.h>
#include <QString>

namespace PowerCommForwarder::Scada {
struct RuntimeBundleStoreBudget {
    static constexpr qsizetype MaximumTasks = 16;
    static constexpr qint64 MaximumDiskBytes = qint64(1024) * 1024 * 1024;
};
struct RuntimeBundleReceipt {
    QString publicationId;
    QByteArray manifestSha256;
    quint64 generation = 0;
};
struct CommittedRuntimeBundle {
    RuntimeBundleReceipt receipt;
    PowerComm::ForwardWire::RuntimeBundle bundle;
};
// Local execution subset; the caller owns authorization and activation. Staging
// cannot change the committed pointer. Only an explicit successful activation
// commits a receipt. The original publication id remains the reconciliation key.
class RuntimeBundleStore final {
public:
    explicit RuntimeBundleStore(QString directory) : m_directory(std::move(directory)) {}
    bool stage(QStringView publicationId, const PowerComm::ForwardWire::RuntimeBundle &, QString *error = nullptr,
               std::optional<PowerComm::ForwardModel::DecodedRuntimeBundle> *decoded = nullptr) const;
    bool stageBlock(QStringView publicationId, const PowerComm::ForwardWire::RuntimeBundleManifest &,
        qsizetype index, QByteArrayView bytes, QString *error = nullptr) const;
    std::optional<PowerComm::ForwardWire::RuntimeBundle> staged(QStringView publicationId, QString *error = nullptr) const;
    bool commit(QStringView publicationId, const QByteArray &manifestSha256,
                quint64 expectedGeneration, QString *error = nullptr) const;
    std::optional<CommittedRuntimeBundle> committed(QString *error = nullptr,
               std::optional<PowerComm::ForwardModel::DecodedRuntimeBundle> *decoded = nullptr) const;
private:
    QString m_directory;
};
} // namespace PowerCommForwarder::Scada
