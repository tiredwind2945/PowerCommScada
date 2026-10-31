#pragma once
#include <QByteArray>
#include <QJsonObject>
#include <QString>

namespace powercommscada::project {
// Read-only projection of the four RCD forwarding sections. No configuration
// is changed, and output numbers never become acquisition input addresses.
struct RcdInspectionResult { QJsonObject value; QString error; bool unavailable = false; explicit operator bool() const { return error.isEmpty(); } };
RcdInspectionResult inspectRcd(const QByteArray &input);
}
