#include "powercommscada/project/EventInputPackageCodec.h"
#include "powercommscada/integration/forward/EventBatch.h"
#include <QJsonDocument>
#include <QJsonObject>
namespace powercommscada::project {
namespace {
bool valid(const event::EventInputBatch &b) {
    if (b.events.isEmpty() || b.events.size()>100) return false;
    const auto revision=b.events.first().toObject().value("effectiveConfigRevision");
    QJsonObject wire{{"protocolVersion","1"},{"schemaVersion",1},{"messageType","EventBatch"},
        {"projectId",b.projectId},{"nodeId",b.nodeId},{"streamId",b.streamId},
        {"instanceId","backup"},{"configRevision",revision},{"events",b.events}};
    integration::forward_::EventBatch decoded;
    return integration::forward_::EventBatchCodec::decode(QJsonDocument(wire).toJson(QJsonDocument::Compact),&decoded);
}
}
PackageParticipantDescriptor EventInputPackageCodec::descriptor() {
    return {QStringLiteral("event.inputs"),QStringLiteral("event"),1,
        {QStringLiteral("project.metadata")},{PackageCoverage::FullBackup}};
}
QByteArray EventInputPackageCodec::encode(const event::EventInputBatch &b) {
    if (!valid(b)) return {};
    return QJsonDocument(QJsonObject{{"recordType","eventInputPage"},{"schemaVersion",1},
        {"projectId",b.projectId},{"nodeId",b.nodeId},{"streamId",b.streamId},{"events",b.events}}).toJson(QJsonDocument::Compact);
}
bool EventInputPackageCodec::decode(QByteArrayView bytes, ProjectPackageImportMode mode,
    std::optional<event::EventInputBatch> *out) {
    if (!out || bytes.isEmpty() || bytes.size()>1024*1024) return false;
    const auto o=QJsonDocument::fromJson(bytes.toByteArray()).object();
    if (o.size()!=6 || o.value("recordType")!="eventInputPage" || o.value("schemaVersion")!=1) return false;
    event::EventInputBatch b{o.value("projectId").toString(),o.value("nodeId").toString(),
        o.value("streamId").toString(),o.value("events").toArray()};
    if (!valid(b)) return false;
    if (mode==ProjectPackageImportMode::BackupRestore) *out=b;
    else out->reset();
    return true;
}
}
