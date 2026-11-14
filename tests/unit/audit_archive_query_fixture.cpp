#include "audit_archive_query_fixture.h"
#include "powercommscada/identity/audit/AuditClassification.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QTextStream>
int main(int argc,char **argv){
    QCoreApplication app(argc,argv);using namespace powercommscada::identity::audit;
    const auto bytes=AuditRetention::encode(audit_query_fixture::archive());if(bytes.isEmpty())return 2;
    QTextStream(stdout)<<QJsonDocument(QJsonObject{{"archive",QJsonDocument::fromJson(bytes).object()},
        {"archiveSha256",QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex())},
        {"classificationSha256",QString::fromLatin1(auditClassificationDigest())}}).toJson(QJsonDocument::Compact)<<'\n';
    return 0;
}
