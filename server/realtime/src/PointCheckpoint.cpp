#include "powercommscada/realtime/PointCheckpoint.h"

#include "powercommscada/realtime/PointPartitionCheckpointCodec.h"

#include <QCryptographicHash>

#include <utility>

namespace powercommscada::realtime {
namespace {
bool fail(QStringView reason, QString *error)
{
    if (error) *error = reason.toString();
    return false;
}

QString digest(const QByteArray &bytes)
{
    return QString::fromLatin1(QCryptographicHash::hash(
        bytes, QCryptographicHash::Sha256).toHex());
}
}

bool makePointCheckpoint(const PointPartitionSnapshot &snapshot,
                         PointCheckpoint *checkpoint, QString *error)
{
    if (!checkpoint || snapshot.availability != PartitionAvailability::Current)
        return fail(u"只能从当前完整快照生成检查点", error);
    QByteArray encoded;
    if (!PointPartitionCheckpointCodec::encode(snapshot, &encoded, error)) return false;
    PointCheckpoint result;
    result.projectId = snapshot.identity.projectId;
    result.nodeId = snapshot.identity.nodeId;
    result.configRevision = snapshot.identity.configRevision;
    result.checkpointId = digest(encoded);
    result.nextSequence = snapshot.nextSequence;
    result.encodedSnapshot = std::move(encoded);
    *checkpoint = std::move(result);
    if (error) error->clear();
    return true;
}

bool validatePointCheckpoint(const PointCheckpoint &checkpoint,
                             PointPartitionSnapshot *restored, QString *error)
{
    if (checkpoint.checkpointId.size() != 64
        || checkpoint.checkpointId != digest(checkpoint.encodedSnapshot))
        return fail(u"检查点 ID 与映像不匹配", error);
    PointPartitionSnapshot decoded;
    if (!PointPartitionCheckpointCodec::decode(
            checkpoint.encodedSnapshot, &decoded, error)) return false;
    if (checkpoint.projectId != decoded.identity.projectId
        || checkpoint.nodeId != decoded.identity.nodeId
        || checkpoint.configRevision != decoded.identity.configRevision
        || checkpoint.nextSequence != decoded.nextSequence)
        return fail(u"检查点索引与映像不匹配", error);
    if (restored) *restored = std::move(decoded);
    if (error) error->clear();
    return true;
}

}  // namespace powercommscada::realtime
