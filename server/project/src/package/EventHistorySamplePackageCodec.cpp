#include "powercommscada/project/EventHistorySamplePackageCodec.h"
#include "powercommscada/integration/forward/EventHistorySampleCodec.h"
#include <QJsonDocument>
#include <QJsonObject>
namespace powercommscada::project {
PackageParticipantDescriptor EventHistorySamplePackageCodec::descriptor() {
    return {QStringLiteral("history.eventSamples"),QStringLiteral("history"),1,
        {QStringLiteral("event.inputs")},{PackageCoverage::FullBackup}};
}
QByteArray EventHistorySamplePackageCodec::encode(const history::EventHistorySample &sample) {
    QByteArray encoded;if(!integration::forward_::EventHistorySampleCodec::encode(sample,&encoded)) return {};
    return QJsonDocument(QJsonObject{{"recordType","eventHistorySample"},{"schemaVersion",1},
        {"sampleBase64",QString::fromLatin1(encoded.toBase64())}}).toJson(QJsonDocument::Compact);
}
bool EventHistorySamplePackageCodec::decode(QByteArrayView bytes,ProjectPackageImportMode mode,
    std::optional<history::EventHistorySample> *out) {
    if(!out||bytes.isEmpty()||bytes.size()>100*1024) return false;
    QJsonParseError parse;const auto doc=QJsonDocument::fromJson(bytes.toByteArray(),&parse);const auto o=doc.object();
    if(parse.error!=QJsonParseError::NoError||!doc.isObject()||o.size()!=3||o.value("recordType")!="eventHistorySample"
        ||o.value("schemaVersion")!=1||!o.value("sampleBase64").isString()) return false;
    const auto base64=o.value("sampleBase64").toString().toLatin1();
    const auto decoded=QByteArray::fromBase64(base64,QByteArray::AbortOnBase64DecodingErrors);
    history::EventHistorySample sample;
    if(decoded.toBase64()!=base64||!integration::forward_::EventHistorySampleCodec::decode(decoded,&sample)) return false;
    if(mode==ProjectPackageImportMode::BackupRestore) *out=std::move(sample);
    else out->reset();
    return true;
}
}
