#include "powercommscada/app/PublicationDispatchService.h"
#include "powercommscada/app/PublicationReconciliation.h"

#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QProcess>
#include <QSemaphore>
#include <QSignalSpy>
#include <QSslCertificate>
#include <QSslKey>
#include <QSslSocket>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QtEndian>
#include <algorithm>
#include <atomic>

using namespace powercommscada;
namespace forward_ = integration::forward_;

namespace {
bool certificate(const QString &directory, const QString &name) {
    QProcess process;process.setWorkingDirectory(directory);
    process.start(QStringLiteral("openssl"), {QStringLiteral("req"),QStringLiteral("-x509"),
        QStringLiteral("-newkey"),QStringLiteral("rsa:2048"),QStringLiteral("-nodes"),
        QStringLiteral("-days"),QStringLiteral("1"),QStringLiteral("-keyout"),name+".key",
        QStringLiteral("-out"),name+".crt",QStringLiteral("-subj"),"/CN="+name,
        QStringLiteral("-addext"),QStringLiteral("subjectAltName=DNS:localhost")});
    return process.waitForFinished(10000) && process.exitCode()==0;
}
QSslCertificate cert(const QString &directory,const QString &name) {
    const auto certificates=QSslCertificate::fromPath(directory+"/"+name+".crt",QSsl::Pem);
    return certificates.isEmpty()?QSslCertificate{}:certificates.first();
}
QSslConfiguration clientTls(const QString &directory) {
    auto tls=QSslConfiguration::defaultConfiguration();
    tls.setProtocol(QSsl::TlsV1_3OrLater);tls.setPeerVerifyMode(QSslSocket::VerifyPeer);
    tls.setLocalCertificate(cert(directory,"client"));
    QFile file(directory+"/client.key");
    if (!file.open(QIODevice::ReadOnly)) return {};
    tls.setPrivateKey(QSslKey(file.readAll(),QSsl::Rsa,QSsl::Pem));
    tls.setCaCertificates({cert(directory,"localhost")});return tls;
}
QByteArray frame(QByteArrayView payload) {
    QByteArray result(payload.size()+4,Qt::Uninitialized);
    qToBigEndian<quint32>(quint32(payload.size()),reinterpret_cast<uchar *>(result.data()));
    std::copy(payload.begin(),payload.end(),result.data()+4);return result;
}
QByteArray takeFrame(QSslSocket &socket,QByteArray &buffer) {
    for (int attempt=0;attempt<300;++attempt) {
        buffer+=socket.readAll();
        if (buffer.size()>=4) {
            const auto size=qFromBigEndian<quint32>(reinterpret_cast<const uchar *>(buffer.constData()));
            if (buffer.size()>=qsizetype(size)+4) {
                auto payload=buffer.mid(4,size);buffer.remove(0,size+4);return payload;
            }
        }
        QTest::qWait(10);
    }
    return {};
}
QByteArray hello(const QString &instance) {
    return QJsonDocument(QJsonObject{{"protocolVersion","1"},{"schemaVersion",1},{"messageType","ForwardHello"},
        {"nodeId","node-1"},{"instanceId",instance},{"machineIdentityId","machine-1"},{"mode","managed"},
        {"appliedConfigRevision","revision-1"},{"capabilities",QJsonArray{"configStateQuery"}},
        {"maxBatchBytes",4096},{"supportedValueKinds",QJsonArray{"int64"}},
        {"sourceProtocols",QJsonArray{"iec104"}}}).toJson(QJsonDocument::Compact);
}
project::CurrentPublicationSource publication() {
    const auto now=QDateTime::currentDateTimeUtc();
    project::CurrentPublicationSource value;
    value.task.publicationId="publication-1";value.task.projectId="project-a";
    value.task.nodeId="node-1";value.task.revisionId="revision-1";value.task.initiatedBy="user-1";
    value.task.status=project::PublicationTaskStatus::ActualUnknown;
    value.task.sourceRowVersion=2;value.task.artifactRowVersion=1;
    value.task.createdAtUtc=now.addSecs(-60);value.task.updatedAtUtc=now;
    value.artifact.projectId=value.task.projectId;value.artifact.revisionId=value.task.revisionId;
    value.artifact.nodeId=value.task.nodeId;value.artifact.sourceRowVersion=2;value.artifact.rowVersion=1;
    value.artifact.modelJson="{\"schemaVersion\":6,\"channels\":[]}";
    value.artifact.modelSha256=QCryptographicHash::hash(value.artifact.modelJson,QCryptographicHash::Sha256).toHex();
    value.artifact.createdAtUtc=now.addSecs(-60);value.artifact.updatedAtUtc=now;
    value.task.modelSha256=value.artifact.modelSha256;
    value.projectRowVersion=2;value.revisionRowVersion=2;
    return value;
}
struct CommitActivity {
    std::atomic<bool> entered{false};
    std::atomic<int> commits{0};
    bool reject=false;
    QSemaphore release;
};
struct ReleaseOnExit {
    std::shared_ptr<CommitActivity> activity;
    ~ReleaseOnExit() {activity->release.release();}
};
class Identity final : public identity::IIdentityBackend {
public:
    Identity() {
        current.user.userId="user-1";current.user.username="operator";
        current.user.normalizedUsername="operator";current.user.displayName="Operator";current.user.authzVersion=2;
        current.session=identity::SessionTokenService{}.issue(current.user,QDateTime::currentDateTimeUtc())->record;
        current.authorization.authzVersion=2;
        identity::RoleBinding role;role.subjectId="user-1";role.roleId="publisher";
        role.projectId="project-a";role.scopeType=identity::ScopeType::Project;role.scopeId="project-a";
        role.permissions.insert("project.publish");current.authorization.bindings.append(role);
    }
    identity::AuthenticationResult authenticate(identity::AuthenticationRequest) override {return {};}
    identity::LogoutResult logout(identity::LogoutRequest) override {return {};}
    identity::CurrentSessionResult currentSession(identity::CurrentSessionRequest request) override {
        if (request.rawToken!="test-token") return {};
        return {identity::CurrentSessionOutcome::Success,identity::CurrentSessionDiagnostic::None,
                current,QDateTime::currentDateTimeUtc()};
    }
private:
    identity::CurrentSessionSuccess current;
};
class Tasks final : public project::IPublicationTaskRepository {
public:
    Tasks(project::CurrentPublicationSource source,std::shared_ptr<CommitActivity> activity)
        : current(std::move(source)),activity(std::move(activity)) {}
    persistence::DbResult<project::PublicationRecoverySummary> reconcileInterrupted() override {
        return persistence::DbResult<project::PublicationRecoverySummary>::success({});
    }
    persistence::DbResult<QHash<QString,QString>> activeRevisions(const QSet<QString> &) override {
        return persistence::DbResult<QHash<QString,QString>>::success({});
    }
    persistence::DbResult<project::PublicationTask> createPending(QStringView,const project::NodeRuntimeArtifact &,
        QStringView,QStringView,bool) override {return failure();}
    persistence::DbResult<project::PublicationTask> createPendingFromStored(
        const project::PublicationTaskCreationRequest &,QStringView) override {return failure();}
    persistence::DbResult<std::optional<project::PublicationTask>> find(QStringView) override {
        return persistence::DbResult<std::optional<project::PublicationTask>>::success(current.task);
    }
    persistence::DbResult<project::PublicationTask> expire(QStringView,quint64) override {return failure();}
    persistence::DbResult<project::PublicationTask> transition(QStringView,project::PublicationTaskStatus,
        project::PublicationTaskStatus,quint64) override {return failure();}
    persistence::DbResult<project::PublicationTask> commitAppliedSingleNode(QStringView,quint64,quint64,QStringView) override {
        return failure();
    }
    persistence::DbResult<project::CurrentPublicationSource> loadCurrentSource(
        QStringView id,project::PublicationTaskStatus expected) override {
        if (id!=current.task.publicationId || expected!=current.task.status)
            return persistence::DbResult<project::CurrentPublicationSource>::failure(failure().error());
        return persistence::DbResult<project::CurrentPublicationSource>::success(current);
    }
    persistence::DbResult<project::CurrentPublicationSource> loadLegacyReconciliationSource(QStringView id) override {
        auto result=loadCurrentSource(id,project::PublicationTaskStatus::ActualUnknown);
        if(!result)return result;
        auto source=result.value();source.artifact.modelJson.clear();source.reconciliationMetadataOnly=true;
        return persistence::DbResult<project::CurrentPublicationSource>::success(std::move(source));
    }
    persistence::DbResult<project::PublicationTask> reconcileObservedSingleNode(QStringView id,quint64 version,
        quint64 projectVersion,QStringView revision,QStringView publicationId,QByteArrayView digest) override {
        if (id!=current.task.publicationId || version!=current.task.rowVersion
            || projectVersion!=current.projectRowVersion || revision!=current.task.revisionId
            || publicationId!=current.task.publicationId || digest!=QByteArrayView(current.task.modelSha256))
            return failure();
        activity->entered=true;
        if (!activity->release.tryAcquire(1,30000) || activity->reject) return failure();
        ++activity->commits;current.task.status=project::PublicationTaskStatus::Completed;
        ++current.task.rowVersion;return persistence::DbResult<project::PublicationTask>::success(current.task);
    }
private:
    static persistence::DbResult<project::PublicationTask> failure() {
        return persistence::DbResult<project::PublicationTask>::failure({persistence::DbErrorCode::Unavailable,
            {},QStringLiteral("TEST_COMMIT_REJECTED"),true});
    }
    project::CurrentPublicationSource current;
    std::shared_ptr<CommitActivity> activity;
};
}

class TestPublicationReconciliation final : public QObject {
    Q_OBJECT
private slots:
    void preservesPendingCommitAcrossTransportFailure_data();
    void preservesPendingCommitAcrossTransportFailure();
};
void TestPublicationReconciliation::preservesPendingCommitAcrossTransportFailure_data() {
    QTest::addColumn<bool>("timeout");QTest::addColumn<bool>("rejectCommit");
    QTest::newRow("closed-then-committed")<<false<<false;
    QTest::newRow("deadline-then-committed")<<true<<false;
    QTest::newRow("closed-then-rejected")<<false<<true;
}
void TestPublicationReconciliation::preservesPendingCommitAcrossTransportFailure() {
    QFETCH(bool,timeout);QFETCH(bool,rejectCommit);
    if (!QSslSocket::supportsSsl() || QStandardPaths::findExecutable("openssl").isEmpty())
        QSKIP("TLS backend or OpenSSL CLI unavailable");
    QTemporaryDir directory;QVERIFY(directory.isValid());
    QVERIFY(certificate(directory.path(),"localhost"));QVERIFY(certificate(directory.path(),"client"));
    app::AppConfig::ForwardIngressSettings settings;settings.enabled=true;settings.port=0;
    settings.serverCertificatePath=directory.filePath("localhost.crt");
    settings.serverPrivateKeyPath=directory.filePath("localhost.key");settings.caCertificatePath=directory.filePath("client.crt");
    settings.registrations={{QCryptographicHash::hash(cert(directory.path(),"client").toDer(),QCryptographicHash::Sha256).toHex(),
                             QStringLiteral("node-1"),QStringLiteral("machine-1"),{QStringLiteral("project-a")}}};
    app::ForwardIngress ingress;QString error;
    QVERIFY2(ingress.start(settings,{},&error,[](QStringView,QStringView,QStringView,QString *)
        ->std::optional<QHash<QString,forward_::TrustedSnapshotBinding>> {
            return QHash<QString,forward_::TrustedSnapshotBinding>{};
        }),qPrintable(error));
    QSslSocket socket;socket.setSslConfiguration(clientTls(directory.path()));socket.setPeerVerifyName("localhost");
    socket.connectToHostEncrypted("127.0.0.1",ingress.listeningPort());QTRY_VERIFY_WITH_TIMEOUT(socket.isEncrypted(),5000);
    socket.write(frame(hello("instance-1")));QByteArray buffer;
    QVERIFY(!takeFrame(socket,buffer).isEmpty());QVERIFY(ingress.activeSession(u"node-1"));

    auto activity=std::make_shared<CommitActivity>();activity->reject=rejectCommit;
    const auto source=publication();
    identity::BoundedAuthenticationWorker authentication([](QString *) {return std::make_unique<Identity>();});
    QVERIFY(authentication.start());
    project::BoundedPublicationPreparationWorker publications([source,activity](QString *) {
        return std::make_unique<Tasks>(source,activity);
    });
    QVERIFY(publications.start());ReleaseOnExit unlock{activity};
    app::PublicationDispatchService dispatch(authentication,publications,ingress);
    auto accepted=dispatch.reconcile(source.task,"test-token");
    QTRY_VERIFY_WITH_TIMEOUT(accepted.isFinished(),2000);
    QCOMPARE(accepted.result(),app::PublicationDispatchStartResult::Accepted);
    QPointer<app::PublicationReconciliation> recovery=dispatch.findChild<app::PublicationReconciliation *>();
    QVERIFY(recovery);QSignalSpy blocked(recovery,&app::PublicationReconciliation::blocked);
    QSignalSpy terminal(recovery,&app::PublicationReconciliation::terminal);
    const auto query=QJsonDocument::fromJson(takeFrame(socket,buffer)).object();
    QCOMPARE(query.value("messageType"),QJsonValue("QueryConfigState"));
    QJsonObject proof=query;proof["messageType"]="ConfigState";proof["state"]="committed";
    proof["publicationId"]=source.task.publicationId;proof["actualRevision"]=source.task.revisionId;
    proof["modelSha256"]=QString::fromLatin1(source.task.modelSha256);
    socket.write(frame(QJsonDocument(proof).toJson(QJsonDocument::Compact)));
    QTRY_VERIFY_WITH_TIMEOUT(activity->entered.load(),2000);
    if (!timeout) socket.abort();
    QTRY_VERIFY_WITH_TIMEOUT(!ingress.activeSession(u"node-1"),timeout?12000:2000);
    QTest::qWait(30);
    QVERIFY(recovery);QCOMPARE(blocked.size(),0);QCOMPARE(terminal.size(),0);
    auto overlapping=dispatch.reconcile(source.task,"test-token");
    QTRY_VERIFY_WITH_TIMEOUT(overlapping.isFinished(),2000);
    QCOMPARE(overlapping.result(),app::PublicationDispatchStartResult::Busy);
    activity->release.release();
    if (rejectCommit) {
        QTRY_COMPARE_WITH_TIMEOUT(blocked.size(),1,2000);
        QCOMPARE(blocked.first().first().toString(),QStringLiteral("TEST_COMMIT_REJECTED"));
        QCOMPARE(activity->commits.load(),0);QCOMPARE(terminal.size(),0);
    } else {
        QTRY_COMPARE_WITH_TIMEOUT(terminal.size(),1,3000);
        QCOMPARE(activity->commits.load(),1);QCOMPARE(blocked.size(),0);
        QTRY_COMPARE_WITH_TIMEOUT(ingress.pendingBindingLoads(),qsizetype{0},3000);
        QSslSocket reconnected;reconnected.setSslConfiguration(clientTls(directory.path()));reconnected.setPeerVerifyName("localhost");
        reconnected.connectToHostEncrypted("127.0.0.1",ingress.listeningPort());
        QTRY_VERIFY_WITH_TIMEOUT(reconnected.isEncrypted(),5000);
        reconnected.write(frame(hello("instance-2")));QByteArray reconnectBuffer;
        const auto nextWelcome=QJsonDocument::fromJson(takeFrame(reconnected,reconnectBuffer)).object();
        QCOMPARE(nextWelcome.value("projects").toArray().first().toObject().value("expectedConfigRevision"),
                 QJsonValue(source.task.revisionId));
        reconnected.abort();
    }
    QTRY_VERIFY_WITH_TIMEOUT(recovery.isNull(),2000);
    dispatch.stop();QVERIFY(publications.stop());QVERIFY(authentication.stop());ingress.stop();
}
QTEST_GUILESS_MAIN(TestPublicationReconciliation)
#include "test_publication_reconciliation.moc"
