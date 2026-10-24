#include "powercommscada/project/HistoryRetentionPackageCodec.h"
#include "powercommscada/integration/forward/EventHistorySampleCodec.h"
#include "powercommscada/integration/forward/EventBatch.h"
#include "powercommscada/history/HistorySample.h"
#include <QCryptographicHash>
namespace powercommscada::project {
namespace {
bool valid(const history::HistoryRetentionRecord &r) {
    if(!history::validateHistoryRetentionRecord(r))return false;
    if(r.tableKind!=u"baseline")return true;
    const auto bytes=QByteArray::fromBase64(r.payload["sampleBase64"].toString().toLatin1(),QByteArray::AbortOnBase64DecodingErrors);
    if(bytes.toBase64()!=r.payload["sampleBase64"].toString().toLatin1()||QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex()!=r.payload["sampleSha256"].toString().toLatin1())return false;
    realtime::UtcInstant received;
    if(r.kind==u"history") {
        history::HistorySample sample;if(!history::HistorySampleCodec::decode(bytes,&sample)||sample.identity.projectId!=r.projectId||sample.point.pointId!=r.pointId)return false;received=sample.point.receivedTime;
    } else {
        history::EventHistorySample sample;integration::forward_::ForwardEvent event;
        if(!integration::forward_::EventHistorySampleCodec::decode(bytes,&sample)||!integration::forward_::EventBatchCodec::decodeEvent(sample.event,&event)||sample.stream.projectId!=r.projectId||event.pointId!=std::optional<QString>(r.pointId))return false;received=event.receivedTime;
    }
    const auto lower=r.payload["retainedFrom"].toObject();const auto seconds=lower["seconds"].toString().toLongLong();
    return received.seconds<seconds||(received.seconds==seconds&&received.nanos<quint32(lower["nanos"].toInt()));
}
}
PackageParticipantDescriptor HistoryRetentionPackageCodec::descriptor(){return {"history.retention","history",1,{"project.metadata","history.samples","history.eventSamples"},{PackageCoverage::FullBackup},40};}
QByteArray HistoryRetentionPackageCodec::encode(const history::HistoryRetentionRecord &r){return valid(r)?history::encodeHistoryRetentionRecord(r):QByteArray{};}
bool HistoryRetentionPackageCodec::decode(QByteArrayView bytes,ProjectPackageImportMode mode,std::optional<history::HistoryRetentionRecord> *out,QString *error){
    history::HistoryRetentionRecord record;
    if(!out||!history::decodeHistoryRetentionRecord(bytes,&record)||!valid(record)){if(error)*error=QStringLiteral("历史保留证据无效");return false;}
    if(mode==ProjectPackageImportMode::BackupRestore) {
        // Preserve retention bounds/baselines, never imported destructive authority.
        if(record.tableKind==u"head")record.payload["enabled"]=false;
        if(record.tableKind==u"pin"||record.tableKind==u"operation")record.payload["state"]="archived";
        *out=std::move(record);
    } else out->reset();
    if(error)error->clear();return true;
}
}
