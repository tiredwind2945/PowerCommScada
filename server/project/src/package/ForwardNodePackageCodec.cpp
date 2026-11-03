#include "powercommscada/project/ForwardNodePackageCodec.h"
#include <QDateTime>
#include <QJsonDocument>
#include <QRegularExpression>

namespace powercommscada::project {
PackageParticipantDescriptor ForwardNodePackageCodec::descriptor(QStringView kind) {
    return {QStringLiteral("forward.")+kind.toString(), "forward", 1,
            kind==u"credentials" ? QStringList{} : QStringList{"forward.credentials", "project.metadata"},
            {PackageCoverage::FullBackup}, 52};
}

bool ForwardNodePackageCodec::decode(QStringView kind, QByteArrayView bytes, ProjectPackageImportMode mode,
                                     std::optional<QJsonObject> *out) {
    if (!out || bytes.isEmpty() || bytes.size()>4096) return false;
    QJsonParseError e;
    const auto doc=QJsonDocument::fromJson(bytes.toByteArray(), &e);
    if(e.error!=QJsonParseError::NoError || !doc.isObject()) return false;
    auto o=doc.object();
    static const QRegularExpression id("\\A[A-Za-z0-9][A-Za-z0-9_.:-]{0,63}\\z"),
        sha("\\A[0-9a-f]{64}\\z"), positive("\\A[1-9][0-9]{0,19}\\z"),
        timestamp("\\A[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}\\.[0-9]{6}Z\\z");
    auto validId=[&](const char *key){ return o[key].isString() && id.match(o[key].toString()).hasMatch(); };
    auto version=[&](const char *key){ bool ok=false; const auto s=o[key].toString();
        const auto v=s.toULongLong(&ok); return o[key].isString() && ok && v && positive.match(s).hasMatch(); };
    if(o["schemaVersion"]!=1 || !validId("nodeId") || !o["enabled"].isBool() || !version("rowVersion")) return false;
    for(const auto key:{"createdAt","updatedAt"})
        if(!o[key].isString() || !timestamp.match(o[key].toString()).hasMatch() ||
           !QDateTime::fromString(o[key].toString(),Qt::ISODateWithMs).isValid()) return false;
    if(kind==u"credentials") {
        if(o.size()!=10 || !validId("machineIdentityId") || !o["managed"].isBool() ||
           !o["certificateSha256"].isString() || !sha.match(o["certificateSha256"].toString()).hasMatch() || !version("authzVersion")) return false;
    } else if(kind==u"projectGrants") {
        if(o.size()!=7 || !validId("projectId")) return false;
    } else return false;
    if(mode==ProjectPackageImportMode::BackupRestore) { o["enabled"]=false; *out=std::move(o); }
    else out->reset();
    return true;
}
}
