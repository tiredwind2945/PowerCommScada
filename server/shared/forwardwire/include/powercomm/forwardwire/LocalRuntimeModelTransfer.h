#pragma once

#include <QByteArray>
#include <QByteArrayView>
#include <QString>
#include <optional>

namespace PowerComm::ForwardWire {

// One bounded in-memory transfer. Caller must enforce peer identity, deadline,
// runtime model validity and configuration authority independently.
class LocalRuntimeModelTransfer final {
public:
    static constexpr qsizetype MaximumModelBytes = 256 * 1024 * 1024;
    static constexpr qsizetype MaximumChunkBytes = 512 * 1024;
    struct Prepared {
        QString transferId;
        qint64 generation = 0;
        QByteArray configurationSha256, modelSha256, model;
    };
    bool begin(const QString &transferId, qint64 generation, const QByteArray &configurationSha256,
               const QByteArray &modelSha256, qsizetype totalBytes);
    bool append(QStringView transferId, qsizetype offset, QByteArrayView bytes);
    std::optional<Prepared> finish(QStringView transferId);
    void reset();
    bool active() const { return m_active; }
private:
    Prepared m_candidate;
    qsizetype m_total = 0;
    bool m_active = false;
};
}
