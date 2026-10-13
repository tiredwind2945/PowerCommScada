#include "powercommscada/project/EventConsumerCheckpointPackageCodec.h"
#include "powercommscada/alarm/AlarmEventRecovery.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
namespace powercommscada::project {
namespace {
bool valid(const event::EventConsumerCheckpoint &c) {
    static const QRegularExpression id(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._:-]{0,63}\\z"));
    return id.match(c.stream.projectId).hasMatch() && id.match(c.stream.nodeId).hasMatch()
        && id.match(c.stream.streamId).hasMatch()
        && (c.consumerId==u"history-events-v1" || c.consumerId==u"alarm-events-v1")
        && c.nextSequence>0 && c.rowVersion>0 && c.stateBytes.size()<=8*1024*1024
        && (c.consumerId != u"alarm-events-v1"
            || alarm::AlarmEventRecovery::validateState(c.stream, c.nextSequence, c.stateBytes));
}
}
PackageParticipantDescriptor EventConsumerCheckpointPackageCodec::descriptor() {
    return {QStringLiteral("event.consumerCheckpoints"),QStringLiteral("event"),1,
        {QStringLiteral("event.inputs")},{PackageCoverage::FullBackup}};
}
QByteArray EventConsumerCheckpointPackageCodec::encode(const event::EventConsumerCheckpoint &c) {
    if(!valid(c)) return {};
    return QJsonDocument(QJsonObject{{"recordType","eventConsumerCheckpoint"},{"schemaVersion",1},
        {"projectId",c.stream.projectId},{"nodeId",c.stream.nodeId},{"streamId",c.stream.streamId},
        {"consumerId",c.consumerId},{"nextSequence",QString::number(c.nextSequence)},
        {"rowVersion",QString::number(c.rowVersion)},{"stateBase64",QString::fromLatin1(c.stateBytes.toBase64())}}).toJson(QJsonDocument::Compact);
}
bool EventConsumerCheckpointPackageCodec::decode(QByteArrayView bytes,ProjectPackageImportMode mode,
    std::optional<event::EventConsumerCheckpoint> *out) {
    if(!out || bytes.isEmpty() || bytes.size()>12*1024*1024) return false;
    QJsonParseError parse;const auto doc=QJsonDocument::fromJson(bytes.toByteArray(),&parse);const auto o=doc.object();
    if(parse.error!=QJsonParseError::NoError || !doc.isObject() || o.size()!=9
        ||o.value("recordType")!="eventConsumerCheckpoint"||o.value("schemaVersion")!=1||!o.value("stateBase64").isString()) return false;
    event::EventConsumerCheckpoint c;
    c.stream={o.value("projectId").toString(),o.value("nodeId").toString(),o.value("streamId").toString()};
    c.consumerId=o.value("consumerId").toString();bool nextOk=false,rowOk=false;
    const auto next=o.value("nextSequence").toString(),row=o.value("rowVersion").toString();
    c.nextSequence=next.toULongLong(&nextOk);c.rowVersion=row.toULongLong(&rowOk);
    const auto base64=o.value("stateBase64").toString().toLatin1();
    c.stateBytes=QByteArray::fromBase64(base64,QByteArray::AbortOnBase64DecodingErrors);
    if(!nextOk||!rowOk||QString::number(c.nextSequence)!=next||QString::number(c.rowVersion)!=row
        ||c.stateBytes.toBase64()!=base64||!valid(c)) return false;
    if(mode==ProjectPackageImportMode::BackupRestore) {
        c.nextSequence=1;c.rowVersion=0;c.stateBytes.clear();*out=std::move(c);
    } else out->reset();
    return true;
}
}
