#pragma once

#include <QByteArray>
#include <QString>

namespace powercommscada::persistence::mysql::observation_storage {

// A record is independently readable given its immutable parent stream.
// Never depend on a previous row, which could have been removed by retention.
QByteArray streamDictionary(QStringView streamId, const QByteArray &contextBytes);
// The caller always validates the original bytes, identity and SHA-256.
QByteArray encode(const QByteArray &canonical, const QByteArray &preset = {});
QByteArray decode(const QByteArray &stored, const QByteArray &preset = {});

// Only for the package preflight. Decoding and verification remain mandatory.
QString canonicalSizeSql(QStringView column);

} // namespace powercommscada::persistence::mysql::observation_storage
