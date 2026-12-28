#pragma once

#include <QByteArray>
#include <QJsonObject>

namespace powercommscada::project {

// Validate self-contained site data. Station and device ownership must also
// be checked against the directory in the same project revision.
bool validateAuxiliarySite(const QJsonObject &model, QString *error = nullptr);
bool validateAuxiliarySites(const QJsonObject &sites, QString *error = nullptr);

// Decode and check the embedded file of a main scene, zone or far LOD.
// Callers must verify revision, site membership and authorization separately.
bool decodeAuxiliarySiteGlb(const QJsonObject &asset, QByteArray *bytes, QString *error = nullptr);

} // namespace powercommscada::project
