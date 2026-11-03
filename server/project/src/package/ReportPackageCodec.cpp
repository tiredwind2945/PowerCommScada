#include "powercommscada/project/ReportPackageCodec.h"
#include "powercommscada/report/Report.h"
#include <QJsonDocument>
#include <QCryptographicHash>
#include <QRegularExpression>
#include <QSet>
namespace powercommscada::project {
PackageParticipantDescriptor ReportPackageCodec::descriptor(QStringView kind){return {"report."+kind.toString(),"report",1,kind==u"tasks"?QStringList{"project.metadata","identity.accounts"}:QStringList{"report.tasks"},{PackageCoverage::FullBackup},51};}
bool ReportPackageCodec::decode(QStringView kind,QByteArrayView raw,ProjectPackageImportMode mode,std::optional<QJsonObject> *out,QString *error){auto fail=[&]{if(error)*error=QStringLiteral("报表备份记录或摘要无效");return false;};if(!out||raw.size()>12*1024*1024)return fail();auto doc=QJsonDocument::fromJson(raw.toByteArray());if(!doc.isObject())return fail();auto o=doc.object();static QRegularExpression id("\\A[A-Za-z0-9][A-Za-z0-9_.:-]{0,63}\\z");for(auto k:{"projectId","operationId"})if(!id.match(o[k].toString()).hasMatch())return fail();
 if(kind==u"tasks"){QJsonObject request;for(auto k:{"schemaVersion","projectId","operationId","kind","fromDate","throughDate","pointIds","toleranceMinutes"})request[k]=o[k];report::Request r;if(!report::parseRequest(request,&r)||!id.match(o["actorUserId"].toString()).hasMatch()||!QSet<QString>{"queued","running","completed","failed","cancelled","interrupted","deleted"}.contains(o["state"].toString())||o["rowCount"].toInt(-1)<0||o["rowCount"].toInt()>report::MaximumRows||o["requestHash"]!=QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(report::requestJson(r)).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex())||!o["frozen"].isObject())return fail();}
 else if(kind==u"chunks"){const auto b=QByteArray::fromBase64(o["contentBase64"].toString().toLatin1());const auto rows=QJsonDocument::fromJson(b);if(o["chunkIndex"].toInt(-1)<0||o["chunkIndex"].toInt()>999||b.isEmpty()||b.size()>8*1024*1024||b.toBase64()!=o["contentBase64"].toString().toLatin1()||QString::fromLatin1(QCryptographicHash::hash(b,QCryptographicHash::Sha256).toHex())!=o["sha256"]||!rows.isArray()||rows.array().isEmpty()||rows.array().size()>100||rows.array().size()!=o["rowCount"].toInt())return fail();}
 else if(kind==u"audit"){if(!id.match(o["auditId"].toString()).hasMatch()||!id.match(o["actorUserId"].toString()).hasMatch()||!QSet<QString>{"create","running","completed","failed","cancelled","interrupted","deleted","print","export"}.contains(o["action"].toString())||!QDateTime::fromString(o["createdAt"].toString(),Qt::ISODateWithMs).isValid())return fail();}
 else return fail();if(mode==ProjectPackageImportMode::BackupRestore){if(kind==u"tasks"&&(o["state"]=="queued"||o["state"]=="running")){o["state"]="interrupted";o["rowCount"]=0;o["errorCode"]="REPORT_RESTORE_INTERRUPTED";o.remove("resultSha256");}*out=o;}else out->reset();return true;
}
}
