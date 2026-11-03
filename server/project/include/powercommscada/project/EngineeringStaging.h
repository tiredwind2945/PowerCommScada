#pragma once
#include "powercommscada/project/EngineeringInspection.h"
namespace powercommscada::project {
struct EngineeringStagingTask {
    QString projectId,revisionId,taskId,inspectionId,actorUserId,inputSha256,state="parsing",afterPointId;
    quint64 setupRowVersion=0,revisionRowVersion=0,rowVersion=1;
    int fileIndex=0,afterSourceRow=0,rowCount=0;
    QJsonObject counts,reviewPlan,preparation,verification,commit;
    QDateTime createdAt,updatedAt;
};
struct EngineeringStagingPageQuery {quint64 expectedVersion=0;int afterRow=0,limit=50;QString status,text;};
struct EngineeringStagingPage {EngineeringStagingTask task;QJsonArray rows;int total=0,nextAfterRow=0;};
QJsonObject engineeringStagingJson(const EngineeringStagingTask &);
bool decodeEngineeringStaging(QByteArrayView,EngineeringStagingTask *);
bool validateEngineeringStagedRow(const QJsonObject &);
QString engineeringStableId(QStringView prefix,const QStringList &parts);
QJsonObject engineeringComparablePoint(const LogicalPoint &);
QJsonObject engineeringStagedDifference(const QJsonObject &candidate,const std::optional<LogicalPoint> &current,const QJsonObject &generated);
struct EngineeringParsedChunk {QJsonArray rows;int lastRow=0;bool more=false;};
std::optional<EngineeringParsedChunk> parseEngineeringStagingChunk(const EngineeringInputState &,const EngineeringInspectionTask &,int fileIndex,int afterRow,const std::function<bool()> &cancelled);
class EngineeringStagingPackageCodec {
public:
    static PackageParticipantDescriptor descriptor();
    static PackageParticipantDescriptor rowDescriptor();
    static QByteArray encode(const EngineeringStagingTask &);
    static bool decode(QByteArrayView,ProjectPackageImportMode,std::optional<EngineeringStagingTask> *);
    static QByteArray encodeRow(const QJsonObject &);
    static bool decodeRow(QByteArrayView,ProjectPackageImportMode,std::optional<QJsonObject> *);
};
}
