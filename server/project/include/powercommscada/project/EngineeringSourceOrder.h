#pragma once

#include <QJsonObject>
#include <QJsonArray>
#include <QStringList>
#include <optional>

namespace powercommscada::project {
// Derive a deterministic display order from saved engineering sources. The
// supplied origins may come from either the embedded or per-point baseline.
// Points without usable provenance follow the imported points by stable ID.
// A null result means an existing workbook could not be inspected safely.
std::optional<QStringList> engineeringSourceOrder(const QJsonObject &setup,
    const QJsonObject &origins, const QStringList &pointIds);
// Reparse the saved originals using the common importer. Missing or ambiguous
// provenance is omitted; callers must never invent order for those points.
std::optional<QJsonArray> engineeringOriginalOrder(const QJsonObject &setup,
    const QJsonObject &origins, QStringView channelId);
}
