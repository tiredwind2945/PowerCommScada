#pragma once

#include <QByteArray>
#include <QString>
#include <memory>

namespace powercommscada::persistence::mysql::observation_storage {

// A record is independently readable given its immutable parent stream.
// Never depend on a previous row, which could have been removed by retention.
QByteArray streamDictionary(QStringView streamId, const QByteArray &contextBytes);
// A single group can share zlib workspace, never history between records.
class GroupEncoder {
public:
    explicit GroupEncoder(QByteArray preset);
    ~GroupEncoder();
    QByteArray encode(const QByteArray &canonical);
private:
    struct Workspace;
    std::unique_ptr<Workspace> m_workspace;
    QByteArray m_preset;
};
// The caller always validates the original bytes, identity and SHA-256.
QByteArray encode(const QByteArray &canonical, const QByteArray &preset = {});
QByteArray decode(const QByteArray &stored, const QByteArray &preset = {});

// Only for the package preflight. Decoding and verification remain mandatory.
QString canonicalSizeSql(QStringView column);

} // namespace powercommscada::persistence::mysql::observation_storage
