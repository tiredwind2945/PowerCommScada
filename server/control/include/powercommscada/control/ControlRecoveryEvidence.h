#pragma once
#include "ControlRecovery.h"
#include <powercomm/controlwire/ProtocolRecovery.h>
#include <limits>

namespace powercommscada::control {
// A release changes only its release metadata and the journal CAS version.
// Matching the immutable command ID alone would accept another execution or
// another journal after a node restart.
inline bool controlReleaseReceiptMatchesReview(const QJsonObject &receipt,const QJsonObject &review) {
    using namespace PowerComm::ControlWire;
    const auto before=review["evidence"].toObject()["record"].toObject(),after=receipt["record"].toObject();
    if(!validJournalRecord(before)||!validJournalRecord(after)||before["legacyUnmapped"]!=QJsonValue(false)
        ||after["released"]!=QJsonValue(true)||after["releaseId"]!=review["operationId"]
        ||receipt["journalVersion"]!=after["version"]
        ||receipt["journalSha256"]!=QString::fromLatin1(journalRecordDigest(after)))return false;
    auto original=before,returned=after;
    for(const auto key:{"version","released","releaseId","releaseSha256","releaseReviewVersion","releasedAt"}){
        original.remove(key);returned.remove(key);
    }
    if(original!=returned)return false;
    const auto version=before["version"].toString().toULongLong();
    if(before["released"].toBool()){
        if(before!=after)return false;
    }else if(version==std::numeric_limits<quint64>::max()||after["version"]!=QString::number(version+1))return false;
    const auto approved=[&](const QJsonObject &candidate){
        return candidate["reviewSha256"]==after["releaseSha256"]&&candidate["reviewVersion"]==after["releaseReviewVersion"]
            &&!candidate["approvedBy"].toString().isEmpty()&&candidate["approvedBy"]!=candidate["requestedBy"]
            &&candidate["approvedActor"].toObject()["actorId"]==candidate["approvedBy"]
            &&candidate["requestedActor"].toObject()["actorId"]==candidate["requestedBy"];
    };
    if(approved(review))return true;
    for(const auto &past:review["reviews"].toArray())if(approved(past.toObject()))return true;
    return false;
}
} // namespace powercommscada::control
