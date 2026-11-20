#pragma once
#include "PublicationTask.h"
#include "powercommscada/identity/SessionService.h"
#include "powercommscada/persistence/DbContracts.h"
#include <QJsonObject>
#include <QVector>

namespace powercommscada::project {
inline constexpr qsizetype MaximumPublicationBatchNodes=16;
struct PublicationBatchNode {
    PublicationTask task;
    quint64 inputCount=0;
    bool derived=false;
    QJsonObject appliedProof;
    QJsonObject readyProof;
    quint64 rowVersion=1;
};
struct PublicationBatch {
    QString batchId,projectId,revisionId,operationId,initiatedBy,expectedActualRevision;
    QByteArray requestSha256;
    quint64 sourceRowVersion=0,projectRowVersion=0,rowVersion=1;
    QString status=QStringLiteral("pending_authorization");
    QVector<PublicationBatchNode> nodes;
    QDateTime createdAtUtc,updatedAtUtc;
};
struct PublicationBatchNodeRequest { QString nodeId;quint64 artifactRowVersion=0; };
struct PublicationBatchCreate {
    QString projectId,revisionId,batchId,operationId;
    quint64 expectedProjectRowVersion=0,expectedRevisionRowVersion=0;
    QVector<PublicationBatchNodeRequest> nodes;
};
struct PublicationBatchCommand {
    QString projectId,batchId,operationId,action,nodeId;
    quint64 expectedBatchRowVersion=0;
    QJsonObject proof;
};
// Structural evidence only; the repository must also bind this vector to the
// stored plan and the runtime must revalidate the live session at use time.
bool validatePartitionReadyProof(const QJsonObject &, quint64 inputCount);
bool pointDependencyPublication(const PublicationBatchNode &);
bool validateConfigurationReadyProof(const QJsonObject &);
bool validateConfigurationAppliedProof(const QJsonObject &);
QString publicationBatchTaskId(QStringView batchId,QStringView nodeId,bool first);
bool validatePublicationBatch(const PublicationBatch &,QString *error=nullptr);
QJsonObject publicationBatchJson(const PublicationBatch &);
bool decodePublicationBatch(const QJsonObject &,PublicationBatch *,QString *error=nullptr);
QByteArray publicationBatchRequestDigest(const PublicationBatchCreate &,QStringView actor);
bool publicationBatchAuthorized(const identity::CurrentSessionResult &,QStringView projectId,bool activation);
class IPublicationBatchRepository {
public:
    virtual ~IPublicationBatchRepository()=default;
    virtual persistence::DbResult<QJsonObject> sources(QStringView projectId,QStringView revisionId)=0;
    virtual persistence::DbResult<PublicationBatch> create(const PublicationBatchCreate &,const identity::CurrentSessionResult &)=0;
    virtual persistence::DbResult<std::optional<PublicationBatch>> find(QStringView projectId,QStringView batchId)=0;
    virtual persistence::DbResult<std::optional<PublicationBatch>> operation(QStringView projectId,QStringView operationId)=0;
    virtual persistence::DbResult<PublicationBatch> command(const PublicationBatchCommand &,const identity::CurrentSessionResult &)=0;
    virtual persistence::DbResult<quint64> recover()=0;
};
}
