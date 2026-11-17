#include "powercomm/forwardwire/LocalRuntimeModelTransfer.h"

#include <QCryptographicHash>
#include <QRegularExpression>
#include <utility>

namespace PowerComm::ForwardWire {
namespace {
bool sha256(const QByteArray &v) {
    if (v.size() != 64) return false;
    for (const auto c : v) if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}
}
bool LocalRuntimeModelTransfer::begin(const QString &transferId, qint64 generation,
    const QByteArray &configurationSha256, const QByteArray &modelSha256, qsizetype totalBytes) {
    static const QRegularExpression id("^[A-Za-z0-9][A-Za-z0-9_.:-]{0,127}$");
    if (m_active || !id.match(transferId).hasMatch() || generation <= 0 || !sha256(configurationSha256)
        || !sha256(modelSha256) || totalBytes <= 0 || totalBytes > MaximumModelBytes) return false;
    m_candidate = {transferId,generation,configurationSha256,modelSha256,{}};
    m_total = totalBytes; m_active = true; return true;
}
bool LocalRuntimeModelTransfer::append(QStringView transferId, qsizetype offset, QByteArrayView bytes) {
    if (!m_active || transferId != m_candidate.transferId || offset != m_candidate.model.size()
        || bytes.isEmpty() || bytes.size() > MaximumChunkBytes || bytes.size() > m_total - offset) {
        reset(); return false;
    }
    m_candidate.model.append(bytes.data(),bytes.size()); return true;
}
std::optional<LocalRuntimeModelTransfer::Prepared> LocalRuntimeModelTransfer::finish(QStringView transferId) {
    if (!m_active || transferId != m_candidate.transferId || m_candidate.model.size() != m_total
        || QCryptographicHash::hash(m_candidate.model,QCryptographicHash::Sha256).toHex() != m_candidate.modelSha256) {
        reset(); return std::nullopt;
    }
    auto result = std::move(m_candidate); reset(); return result;
}
void LocalRuntimeModelTransfer::reset() { m_candidate = {}; m_total = 0; m_active = false; }
}
