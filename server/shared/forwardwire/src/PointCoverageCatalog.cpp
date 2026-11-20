#include "powercomm/forwardwire/PointCoverageCatalog.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <algorithm>

namespace PowerComm::ForwardWire {
QByteArray pointCoverageCatalogDigest(QStringView projectId, QStringView revisionId,
    QStringView nodeId, QVector<PointCoverageBinding> bindings)
{
    static const QRegularExpression id(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._:-]{0,63}\\z"));
    const auto valid = [&](QStringView value) { return id.matchView(value).hasMatch(); };
    if (!valid(projectId) || !valid(revisionId) || !valid(nodeId) || bindings.size() > 200000)
        return {};
    std::sort(bindings.begin(), bindings.end(), [](const auto &a, const auto &b) {
        return a.pointId < b.pointId;
    });
    QJsonArray rows;
    QString previous;
    for (const auto &binding : bindings) {
        if (!valid(binding.pointId) || !valid(binding.bindingId) || !valid(binding.channelId)
            || !valid(binding.sourceProtocol) || !valid(binding.valueKind)
            || binding.pointId == previous) return {};
        rows.append(QJsonArray{binding.pointId, binding.bindingId, binding.channelId,
            binding.sourceProtocol, binding.valueKind, int(binding.typeId)});
        previous = binding.pointId;
    }
    return QCryptographicHash::hash(QJsonDocument(QJsonArray{1, projectId.toString(),
        revisionId.toString(), nodeId.toString(), rows}).toJson(QJsonDocument::Compact),
        QCryptographicHash::Sha256);
}
} // namespace PowerComm::ForwardWire
