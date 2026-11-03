#include "powercommscada/project/PartitionCheckpointPackageCodec.h"
#include "PackageSnapshotPrivate.h"
#include "PackageSnapshotRetentionPrivate.h"

#include "powercommscada/history/HistorySample.h"
#include "powercommscada/integration/forward/EventBatch.h"
#include "powercommscada/integration/forward/EventHistorySampleCodec.h"
#include "powercommscada/project/EventConsumerCheckpointPackageCodec.h"
#include "powercommscada/project/EventHistorySamplePackageCodec.h"
#include "powercommscada/project/EventInputPackageCodec.h"
#include "powercommscada/project/EventInputStreamPackageCodec.h"
#include "powercommscada/project/HistorySamplePackageCodec.h"
#include "powercommscada/project/PointCheckpointPackageCodec.h"

#include <limits>

namespace powercommscada::persistence::mysql::package_snapshot {
namespace {

constexpr auto Restore = project::ProjectPackageImportMode::BackupRestore;

qint64 signedNumber(const QVariant &value)
{
    bool ok = false;
    const auto result = value.toString().toLongLong(&ok);
    require(!value.isNull() && ok);
    return result;
}

void publishedRevision(const QMap<QString, QString> &revisions,
                       const QString &projectId, const QString &revisionId)
{
    require(revisions.contains(revisionId) && revisions.value(revisionId) == projectId,
            QStringLiteral("PACKAGE_SNAPSHOT_DATA_REVISION_INVALID"));
}

bool sameStream(const event::EventInputStreamCheckpoint &stream,
                const QString &projectId, const QString &nodeId, const QString &streamId)
{
    return stream.projectId == projectId && stream.nodeId == nodeId && stream.streamId == streamId;
}

} // namespace

void captureData(Context &c)
{
    // Finish this query before any data scan; an active forward-only result is
    // never nested with another query on the same connection.
    QMap<QString, QString> revisions;
    c.scan(QStringLiteral("SELECT revision_id,project_id FROM project_revisions "
                          "WHERE revision_status='published' ORDER BY revision_id"),
        [&](QSqlQuery &q) {
            require(c.projectIndex.contains(q.value(1).toString()),
                    QStringLiteral("PACKAGE_SNAPSHOT_PROJECT_REFERENCE_INVALID"));
            if (revisions.size() >= 10000)
                fail(QStringLiteral("PACKAGE_SNAPSHOT_REVISION_LIMIT"), DbErrorCode::CapacityExceeded);
            revisions.insert(q.value(0).toString(), q.value(1).toString());
        });

    QString afterProject=QStringLiteral(""),afterRevision=QStringLiteral(""),afterNode=QStringLiteral(""),afterPartition=QStringLiteral("");
    for (;;) {
        bool found=false;
        c.scanPrepared(QStringLiteral("SELECT project_id,config_revision,node_id,partition_id,plan_sha256,checkpoint_id,row_version,record_bytes,record_sha256 FROM realtime_partition_checkpoints WHERE (project_id,config_revision,node_id,partition_id)>(?,?,?,?) ORDER BY project_id,config_revision,node_id,partition_id LIMIT 1"),
            {afterProject,afterRevision,afterNode,afterPartition},[&](QSqlQuery &q){
                found=true;afterProject=q.value(0).toString();afterRevision=q.value(1).toString();afterNode=q.value(2).toString();afterPartition=q.value(3).toString();
                const auto bytes=q.value(7).toByteArray();realtime::PartitionCheckpointRecord r;
                require(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex()==q.value(8).toByteArray()
                    &&realtime::decodePartitionCheckpointRecord(bytes,&r),QStringLiteral("PACKAGE_PARTITION_CHECKPOINT_CORRUPT"));
                const auto &p=r.value;const auto &v=p.checkpoint;
                require(v.projectId==afterProject&&v.configRevision==afterRevision&&v.nodeId==afterNode&&p.partitionId==afterPartition
                    &&p.planSha256==q.value(4).toByteArray()&&v.checkpointId==q.value(5).toString()&&r.rowVersion==number(q.value(6)));
                publishedRevision(revisions,v.projectId,v.configRevision);
                c.write(project::PartitionCheckpointPackageCodec::descriptor().participantId,bytes);
            });
        if(!found)break;
    }

    c.scan(QStringLiteral("SELECT project_id,node_id,config_revision,checkpoint_id,next_sequence,"
                          "snapshot_bytes,updated_at FROM realtime_point_checkpoints ORDER BY project_id,node_id"),
        [&](QSqlQuery &q) {
            realtime::PointCheckpoint record;
            record.projectId = q.value(0).toString(); record.nodeId = q.value(1).toString();
            record.configRevision = q.value(2).toString(); record.checkpointId = q.value(3).toString();
            record.nextSequence = number(q.value(4)); record.encodedSnapshot = q.value(5).toByteArray();
            require(utc(q.value(6)).isValid());
            publishedRevision(revisions, record.projectId, record.configRevision);
            require(realtime::validatePointCheckpoint(record),
                    QStringLiteral("PACKAGE_SNAPSHOT_POINT_CHECKPOINT_INVALID"));
            const auto payload = project::PointCheckpointPackageCodec::encode(record);
            std::optional<realtime::PointCheckpoint> restored;
            require(project::PointCheckpointPackageCodec::decode(payload, Restore, &restored) && restored
                    && restored->encodedSnapshot == record.encodedSnapshot,
                    QStringLiteral("PACKAGE_SNAPSHOT_CODEC_INVALID"));
            c.write(project::PointCheckpointPackageCodec::descriptor().participantId, payload);
        });

    c.scan(QStringLiteral("SELECT project_id,node_id,instance_id,stream_id,session_epoch,sequence,"
                          "config_revision,point_id,received_seconds,received_nanos,sample_bytes "
                          "FROM history_samples ORDER BY project_id,node_id,instance_id,stream_id,session_epoch,sequence"),
        [&](QSqlQuery &q) {
            history::HistorySample record;
            require(history::HistorySampleCodec::decode(q.value(10).toByteArray(), &record) && !record.calculated
                && record.identity.projectId == q.value(0).toString()
                && record.identity.nodeId == q.value(1).toString()
                && record.identity.instanceId == q.value(2).toString()
                && record.identity.streamId == q.value(3).toString()
                && record.sessionEpoch == number(q.value(4))
                && record.sequence == number(q.value(5))
                && record.identity.configRevision == q.value(6).toString()
                && record.point.pointId == q.value(7).toString()
                && record.point.receivedTime.seconds == signedNumber(q.value(8))
                && record.point.receivedTime.nanos == number(q.value(9)),
                QStringLiteral("PACKAGE_SNAPSHOT_HISTORY_INDEX_INVALID"));
            publishedRevision(revisions, record.identity.projectId, record.identity.configRevision);
            const auto payload = project::HistorySamplePackageCodec::encode(record);
            std::optional<history::HistorySample> restored;
            require(project::HistorySamplePackageCodec::decode(payload, Restore, &restored) && restored,
                    QStringLiteral("PACKAGE_SNAPSHOT_CODEC_INVALID"));
            c.write(project::HistorySamplePackageCodec::descriptor().participantId, payload);
        });

    c.scan(QStringLiteral("SELECT project_id,point_id,execution_id,sequence,config_revision,definition_sha256,calculated_seconds,calculated_nanos,sample_bytes FROM calculated_history_samples ORDER BY project_id,point_id,execution_id,sequence"),[&](QSqlQuery &q){
        history::HistorySample record;require(history::HistorySampleCodec::decode(q.value(8).toByteArray(),&record)&&record.calculated
            &&record.identity.projectId==q.value(0).toString()&&record.point.pointId==q.value(1).toString()&&(*record.calculated)["executionId"]==q.value(2).toString()
            &&record.sequence==number(q.value(3))&&record.identity.configRevision==q.value(4).toString()&&(*record.calculated)["definitionSha256"]==q.value(5).toString()
            &&record.point.receivedTime.seconds==signedNumber(q.value(6))&&record.point.receivedTime.nanos==number(q.value(7)),QStringLiteral("PACKAGE_SNAPSHOT_CALCULATED_HISTORY_INDEX_INVALID"));
        publishedRevision(revisions,record.identity.projectId,record.identity.configRevision);const auto payload=project::HistorySamplePackageCodec::encodeCalculated(record);std::optional<history::HistorySample> restored;
        require(project::HistorySamplePackageCodec::decodeCalculated(payload,Restore,&restored)&&restored,QStringLiteral("PACKAGE_SNAPSHOT_CODEC_INVALID"));c.write(project::HistorySamplePackageCodec::calculatedDescriptor().participantId,payload);
    });

    event::EventInputStreamCheckpoint current;
    quint64 expected = 1;
    bool hasStream = false;
    const auto finishStream = [&] {
        if (hasStream) require(expected == current.nextSequence,
            QStringLiteral("PACKAGE_SNAPSHOT_EVENT_INPUT_GAP"));
    };
    c.scan(QStringLiteral("SELECT event_inputs_e.project_id,event_inputs_e.node_id,event_inputs_e.stream_id,event_inputs_e.sequence,event_inputs_e.event_id,event_inputs_e.event_bytes,event_input_streams_s.next_sequence FROM event_inputs event_inputs_e LEFT JOIN event_input_streams event_input_streams_s ON event_input_streams_s.project_id=event_inputs_e.project_id AND event_input_streams_s.node_id=event_inputs_e.node_id AND event_input_streams_s.stream_id=event_inputs_e.stream_id ORDER BY event_inputs_e.project_id,event_inputs_e.node_id,event_inputs_e.stream_id,event_inputs_e.sequence"),
        [&](QSqlQuery &q) {
            const auto projectId = q.value(0).toString(), nodeId = q.value(1).toString(), streamId = q.value(2).toString();
            const auto high = number(q.value(6));
            require(high > 0 && c.projectIndex.contains(projectId),
                    QStringLiteral("PACKAGE_SNAPSHOT_EVENT_STREAM_INVALID"));
            if (!hasStream || !sameStream(current, projectId, nodeId, streamId)) {
                finishStream();
                current = {projectId, nodeId, streamId, high, {}};
                current.retainedFrom=retainedLower(c,{"eventInputs",projectId,{},nodeId,streamId});expected=current.retainedFrom;hasStream=true;
            }
            require(current.nextSequence == high, QStringLiteral("PACKAGE_SNAPSHOT_EVENT_STREAM_INVALID"));
            const auto eventObject = object(q.value(5).toByteArray());
            integration::forward_::ForwardEvent original;
            require(integration::forward_::EventBatchCodec::decodeEvent(eventObject, &original)
                && original.sequence == number(q.value(3)) && original.sequence == expected
                && original.sequence < high && original.sequence < std::numeric_limits<quint64>::max()
                && original.eventId == q.value(4).toString(),
                QStringLiteral("PACKAGE_SNAPSHOT_EVENT_INPUT_INVALID"));
            publishedRevision(revisions, projectId, original.effectiveConfigRevision);
            event::EventInputBatch record{projectId, nodeId, streamId, QJsonArray{eventObject}};
            const auto payload = project::EventInputPackageCodec::encode(record);
            std::optional<event::EventInputBatch> restored;
            require(project::EventInputPackageCodec::decode(payload, Restore, &restored) && restored
                && restored->events == record.events, QStringLiteral("PACKAGE_SNAPSHOT_CODEC_INVALID"));
            c.write(project::EventInputPackageCodec::descriptor().participantId, payload);
            ++expected;
        });
    finishStream();

    // The primary key makes sequences unique. Count + min + max independently
    // prove full retention from 1 through high-1, including an empty stream.
    c.scan(QStringLiteral("SELECT event_input_streams_s.project_id,event_input_streams_s.node_id,event_input_streams_s.stream_id,event_input_streams_s.next_sequence,event_input_streams_s.checkpoint_id,COUNT(event_inputs_e.sequence),MIN(event_inputs_e.sequence),MAX(event_inputs_e.sequence) FROM event_input_streams event_input_streams_s LEFT JOIN event_inputs event_inputs_e ON event_inputs_e.project_id=event_input_streams_s.project_id AND event_inputs_e.node_id=event_input_streams_s.node_id AND event_inputs_e.stream_id=event_input_streams_s.stream_id GROUP BY event_input_streams_s.project_id,event_input_streams_s.node_id,event_input_streams_s.stream_id,event_input_streams_s.next_sequence,event_input_streams_s.checkpoint_id ORDER BY event_input_streams_s.project_id,event_input_streams_s.node_id,event_input_streams_s.stream_id"),
        [&](QSqlQuery &q) {
            event::EventInputStreamCheckpoint record{q.value(0).toString(), q.value(1).toString(),
                q.value(2).toString(), number(q.value(3)), q.value(4).toString()};
            require(c.projectIndex.contains(record.projectId) && record.nextSequence > 0,
                    QStringLiteral("PACKAGE_SNAPSHOT_EVENT_STREAM_INVALID"));
            record.retainedFrom=retainedLower(c,{"eventInputs",record.projectId,{},record.nodeId,record.streamId});const auto count=number(q.value(5));
            require(count == record.nextSequence-record.retainedFrom
                && (record.nextSequence == record.retainedFrom ? q.value(6).isNull() && q.value(7).isNull()
                    : !q.value(6).isNull() && !q.value(7).isNull()
                        && number(q.value(6)) == record.retainedFrom && number(q.value(7)) == record.nextSequence - 1),
                QStringLiteral("PACKAGE_SNAPSHOT_EVENT_INPUT_GAP"));
            const auto payload = project::EventInputStreamPackageCodec::encode(record);
            std::optional<event::EventInputStreamCheckpoint> restored;
            require(project::EventInputStreamPackageCodec::decode(payload, Restore, &restored) && restored
                && restored->nextSequence == record.nextSequence && restored->checkpointId == record.checkpointId,
                QStringLiteral("PACKAGE_SNAPSHOT_CODEC_INVALID"));
            const auto participant = project::EventInputStreamPackageCodec::descriptor().participantId;
            c.write(participant, payload);
            QCryptographicHash hash(QCryptographicHash::Sha256);
            hash.addData(payload); hash.addData(QByteArrayView("\n", 1));
            // Reserve space for all 31 participant summaries before retaining
            // per-stream metadata; data may be large, metadata stays bounded.
            if (c.result.watermarks.size() >= 10000 - 31)
                fail(QStringLiteral("PACKAGE_SNAPSHOT_WATERMARK_LIMIT"), DbErrorCode::CapacityExceeded);
            c.result.watermarks.append({participant, record.projectId, record.nodeId, record.streamId,
                record.nextSequence, 1, hash.result().toHex()});
        });

    c.scan(QStringLiteral("SELECT event_consumer_checkpoints_c.project_id,event_consumer_checkpoints_c.node_id,event_consumer_checkpoints_c.stream_id,event_consumer_checkpoints_c.consumer_id,event_consumer_checkpoints_c.next_sequence,event_consumer_checkpoints_c.row_version,event_consumer_checkpoints_c.state_bytes,event_input_streams_s.next_sequence FROM event_consumer_checkpoints event_consumer_checkpoints_c LEFT JOIN event_input_streams event_input_streams_s ON event_input_streams_s.project_id=event_consumer_checkpoints_c.project_id AND event_input_streams_s.node_id=event_consumer_checkpoints_c.node_id AND event_input_streams_s.stream_id=event_consumer_checkpoints_c.stream_id ORDER BY event_consumer_checkpoints_c.project_id,event_consumer_checkpoints_c.node_id,event_consumer_checkpoints_c.stream_id,event_consumer_checkpoints_c.consumer_id"),
        [&](QSqlQuery &q) {
            event::EventConsumerCheckpoint record;
            record.stream = {q.value(0).toString(), q.value(1).toString(), q.value(2).toString()};
            record.consumerId = q.value(3).toString(); record.nextSequence = number(q.value(4));
            record.rowVersion = number(q.value(5)); record.stateBytes = q.value(6).toByteArray();
            record.retainedFrom=retainedLower(c,{"eventInputs",record.stream.projectId,{},record.stream.nodeId,record.stream.streamId});
            require(!q.value(6).isNull() && record.nextSequence > 0 && record.nextSequence <= number(q.value(7)),
                    QStringLiteral("PACKAGE_SNAPSHOT_EVENT_CONSUMER_AHEAD"));
            const auto payload = project::EventConsumerCheckpointPackageCodec::encode(record);
            std::optional<event::EventConsumerCheckpoint> restored;
            require(project::EventConsumerCheckpointPackageCodec::decode(payload, Restore, &restored) && restored
                && (record.retainedFrom>1?(restored->nextSequence==record.nextSequence&&restored->rowVersion==record.rowVersion&&restored->stateBytes==record.stateBytes):(restored->nextSequence==1&&restored->rowVersion==0&&restored->stateBytes.isEmpty())),
                QStringLiteral("PACKAGE_SNAPSHOT_CODEC_INVALID"));
            c.write(project::EventConsumerCheckpointPackageCodec::descriptor().participantId, payload);
        });

    c.scan(QStringLiteral("SELECT history_event_samples_h.project_id,history_event_samples_h.node_id,history_event_samples_h.stream_id,history_event_samples_h.sequence,history_event_samples_h.event_id,history_event_samples_h.point_id,history_event_samples_h.config_revision,history_event_samples_h.received_seconds,history_event_samples_h.received_nanos,history_event_samples_h.sample_bytes,event_inputs_e.event_bytes FROM history_event_samples history_event_samples_h LEFT JOIN event_inputs event_inputs_e ON event_inputs_e.project_id=history_event_samples_h.project_id AND event_inputs_e.node_id=history_event_samples_h.node_id AND event_inputs_e.stream_id=history_event_samples_h.stream_id AND event_inputs_e.sequence=history_event_samples_h.sequence ORDER BY history_event_samples_h.project_id,history_event_samples_h.node_id,history_event_samples_h.stream_id,history_event_samples_h.sequence"),
        [&](QSqlQuery &q) {
            history::EventHistorySample record;
            integration::forward_::ForwardEvent original;
            require(integration::forward_::EventHistorySampleCodec::decode(q.value(9).toByteArray(), &record)
                && integration::forward_::EventBatchCodec::decodeEvent(record.event, &original)
                && record.stream.projectId == q.value(0).toString()
                && record.stream.nodeId == q.value(1).toString()
                && record.stream.streamId == q.value(2).toString()
                && original.sequence == number(q.value(3)) && original.eventId == q.value(4).toString()
                && original.pointId && *original.pointId == q.value(5).toString()
                && original.effectiveConfigRevision == q.value(6).toString()
                && original.receivedTime.seconds == signedNumber(q.value(7))
                && original.receivedTime.nanos == number(q.value(8)),
                QStringLiteral("PACKAGE_SNAPSHOT_EVENT_HISTORY_INDEX_INVALID"));
            require(q.value(10).isNull()?retainedEventMatches(c,{"eventInputs",record.stream.projectId,{},record.stream.nodeId,record.stream.streamId},original.sequence,record.event):record.event==object(q.value(10).toByteArray()),
                    QStringLiteral("PACKAGE_SNAPSHOT_EVENT_HISTORY_SOURCE_INVALID"));
            publishedRevision(revisions, record.stream.projectId, original.effectiveConfigRevision);
            const auto payload = project::EventHistorySamplePackageCodec::encode(record);
            std::optional<history::EventHistorySample> restored;
            require(project::EventHistorySamplePackageCodec::decode(payload, Restore, &restored) && restored
                && restored->event == record.event, QStringLiteral("PACKAGE_SNAPSHOT_CODEC_INVALID"));
            c.write(project::EventHistorySamplePackageCodec::descriptor().participantId, payload);
        });
}

} // namespace powercommscada::persistence::mysql::package_snapshot
