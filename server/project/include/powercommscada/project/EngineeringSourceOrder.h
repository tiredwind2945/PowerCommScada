#pragma once

#include <QJsonObject>
#include <QStringList>
#include <optional>

namespace powercommscada::project {
// Derive a deterministic display order from saved engineering sources. The
// supplied origins may come from either the embedded or per-point baseline.
// Points without usable provenance follow the imported points by stable ID.
// A null result means an existing workbook could not be inspected safely.
std::optional<QStringList> engineeringSourceOrder(const QJsonObject &setup,
    const QJsonObject &origins, const QStringList &pointIds);
}
