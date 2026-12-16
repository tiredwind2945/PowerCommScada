#pragma once

#include <powercomm/forwardwire/RuntimePartitionPlan.h>
#include <QHash>
#include <QJsonObject>

namespace PowerComm::ForwardWire {

struct RuntimeBundlePartition {
    QString partitionId;
    QString channelId;
    qsizetype pointCount = 0;
};
struct RuntimeBundleBlock {
    QString partitionId;
    QByteArray sha256;
    qsizetype byteCount = 0;
    qsizetype pointCount = 0;
};
struct RuntimeBundleManifest {
    QString projectId;
    QString revisionId;
    QString nodeId;
    quint64 sourceRowVersion = 0;
    QByteArray planSha256;
    QVector<RuntimeBundlePartition> partitions;
    QVector<RuntimeBundleBlock> blocks;
    int schemaVersion = 1;
    QJsonObject iec104ControlInventory; // Node-scoped, non-executable metadata; empty = absent.
};
struct RuntimeBundle {
    RuntimeBundleManifest manifest;
    // Ordered exactly as committed by manifest.blocks. No executable file paths.
    QVector<QByteArray> blocks;
};
struct RuntimeBundleLimits {
    static constexpr qsizetype ManifestBytes = 8 * 1024 * 1024;
    // Allows base64 expansion plus the authenticated envelope in a 1 MiB frame.
    static constexpr qsizetype BlockBytes = 700 * 1024;
    static constexpr qsizetype Blocks = 512;
    static constexpr qsizetype TotalBytes = 256 * 1024 * 1024;
};

inline bool runtimeBundleHasMms(const RuntimeBundle &bundle) {
    for(const auto &block:bundle.blocks)
        if(block.contains("\"iec61850Resources\":"))return true;
    return false;
}
// Separate attestation for a catalog covered by the manifest digest; empty for a legacy manifest.
QByteArray runtimeBundleIec104ControlInventorySha256(const RuntimeBundleManifest &);
bool validateRuntimeBundleManifest(const RuntimeBundleManifest &, QString *error = nullptr);
// Activation waits for bounded, serial acquisition initialization as well as
// model loading. Invalid manifests retain the baseline deadline.
int runtimeBundleActivationTimeoutMs(const RuntimeBundleManifest &);
QByteArray encodeRuntimeBundleManifest(const RuntimeBundleManifest &);
std::optional<RuntimeBundleManifest> decodeRuntimeBundleManifest(QByteArrayView, QString *error = nullptr);
bool validateRuntimeBundle(const RuntimeBundle &, QString *error = nullptr);

// Bounded receiver for a single already-authorized publication. Exact duplicate
// chunks are idempotent; wrong contents never overwrite a verified block.
class RuntimeBundleStaging {
public:
    bool begin(RuntimeBundleManifest, QString *error = nullptr);
    bool accept(qsizetype index, QByteArray bytes, QString *error = nullptr);
    bool complete() const;
    std::optional<RuntimeBundle> take();
    void clear();
    qsizetype receivedBytes() const { return m_bytes; }
    qsizetype receivedBlocks() const { return m_received; }
private:
    std::optional<RuntimeBundleManifest> m_manifest;
    QVector<QByteArray> m_blocks;
    qsizetype m_bytes = 0;
    qsizetype m_received = 0;
};
} // namespace PowerComm::ForwardWire
