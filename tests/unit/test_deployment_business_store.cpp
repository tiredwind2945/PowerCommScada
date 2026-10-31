#include "powercommscada/app/DeploymentBusinessStore.h"
#include <QtTest>
#include <QFile>
#include <QTemporaryDir>
#ifdef Q_OS_UNIX
#include <fcntl.h>
#include <sys/file.h>
#include <sys/wait.h>
#include <unistd.h>
#endif
using Store=powercommscada::app::DeploymentBusinessStore;
namespace {
QString base(){auto v=qEnvironmentVariable("PC_STORE_TEST_ROOT");return v.isEmpty()?QStringLiteral("/dev/shm"):v;}
bool file(const QString &path,const QByteArray &data){QFile f(path);return f.open(QIODevice::WriteOnly|QIODevice::Truncate)&&f.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner)&&f.write(data)==data.size()&&f.flush();}
bool provision(const QString &path){return file(path+"/state.lock",{})&&file(path+"/state.json",R"({"schemaVersion":1,"instanceId":"instance-1","business":"","version":"0","operations":[]})");}
Store::Operation operation(QString id=QStringLiteral("op-1"),quint64 version=0){Store::Operation o;o.operationId=id;o.business="forward";o.actorId="user-1";o.grantId="grant-1";o.sessionId="session-1";o.requestId="request-1";o.authzVersion="3";o.timeUtc="2026-10-29T00:00:00.000Z";o.expectedVersion=version;return o;}
}
class StoreTest: public QObject {
    Q_OBJECT
private slots:
void commitAndRecovery(){
#ifdef Q_OS_UNIX
    QTemporaryDir d(base()+"/business-store-XXXXXX");QVERIFY(d.isValid());QVERIFY(provision(d.path()));Store s(d.path(),"instance-1");QCOMPARE(s.read().status,Store::Status::Ok);
    auto o=operation();int calls=0;auto r=s.write(o,[&]{++calls;return true;});QCOMPARE(r.status,Store::Status::Ok);QCOMPARE(calls,3);QCOMPARE(r.version,quint64(1));
    Store restarted(d.path(),"instance-1");QCOMPARE(restarted.read().business,QString("forward"));QCOMPARE(restarted.lookup("op-1").operation->actorId,QString("user-1"));
    QCOMPARE(restarted.write(o,[]{return true;}).status,Store::Status::Ok);auto retry=o;retry.requestId="request-2"; QCOMPARE(restarted.write(retry,[]{return true;}).status,Store::Status::Ok); QCOMPARE(restarted.lookup("op-1").operation->requestId,QString("request-1")); auto otherSession=o;otherSession.sessionId="session-2";QCOMPARE(restarted.write(otherSession,[]{return true;}).status,Store::Status::DuplicateMismatch); auto different=o;different.business="auxiliary";QCOMPARE(restarted.write(different,[]{return true;}).status,Store::Status::DuplicateMismatch);
    QCOMPARE(restarted.write(operation("op-2"),[]{return true;}).status,Store::Status::Conflict);QCOMPARE(Store(d.path(),"other-instance").read().status,Store::Status::Unavailable);
    // A new process must observe the same persisted operation.
    pid_t child=fork();QVERIFY(child>=0);if(child==0){Store c(d.path(),"instance-1");_exit(c.lookup("op-1").status==Store::Status::Ok?0:1);}int status=0;QCOMPARE(waitpid(child,&status,0),child);QVERIFY(WIFEXITED(status)&&WEXITSTATUS(status)==0);
#else
    QSKIP("Unix-only storage is intentionally unavailable on this platform");
#endif
}
void reauthorization(){
#ifdef Q_OS_UNIX
    QTemporaryDir d(base()+"/business-store-XXXXXX");QVERIFY(d.isValid());QVERIFY(provision(d.path()));Store s(d.path(),"instance-1");int n=0;
    QCOMPARE(s.write(operation(),[&]{return ++n==1;}).status,Store::Status::Denied);QCOMPARE(n,2);QCOMPARE(s.read().version,quint64(0));
    n=0;QCOMPARE(s.write(operation(),[&]()->bool{if(++n==2)throw 1;return true;}).status,Store::Status::Denied);QCOMPARE(s.read().version,quint64(0));
    n=0; QCOMPARE(s.write(operation(),[&]{return ++n<3;}).status,Store::Status::Unknown); QCOMPARE(n,3); QCOMPARE(s.lookup("op-1").status,Store::Status::Ok);
#else
    QSKIP("Unix-only storage");
#endif
}
void damagedAndUnsafe(){
#ifdef Q_OS_UNIX
    QTemporaryDir d(base()+"/business-store-XXXXXX");QVERIFY(d.isValid());QVERIFY(provision(d.path()));Store s(d.path(),"instance-1");
    QVERIFY(file(d.path()+"/state.json","{"));QCOMPARE(s.read().status,Store::Status::Unavailable);QCOMPARE(s.write(operation(),[]{return true;}).status,Store::Status::Unavailable);
    QVERIFY(QFile::remove(d.path()+"/state.json"));QCOMPARE(s.read().status,Store::Status::Unavailable);
    QVERIFY(QFile::link(d.path()+"/state.lock",d.path()+"/state.json"));QCOMPARE(s.read().status,Store::Status::Unavailable);QVERIFY(QFile::remove(d.path()+"/state.json"));
    QVERIFY(provision(d.path()));QVERIFY(QFile::remove(d.path()+"/state.lock"));QVERIFY(QFile::link(d.path()+"/state.json",d.path()+"/state.lock"));QCOMPARE(s.read().status,Store::Status::Unavailable);
    const auto alias=d.path()+"-link";QVERIFY(QFile::link(d.path(),alias));QCOMPARE(Store(alias,"instance-1").read().status,Store::Status::Unavailable);QVERIFY(QFile::remove(alias));
#else
    QSKIP("Unix-only storage");
#endif
}
void capacityClosed(){
#ifdef Q_OS_UNIX
    QTemporaryDir d(base()+"/business-store-XXXXXX");QVERIFY(d.isValid());QVERIFY(provision(d.path()));Store s(d.path(),"instance-1");
    for (quint64 i=0;i<512;++i) { auto o=operation(QString("op-%1").arg(i),i); QCOMPARE(s.write(o,[]{return true;}).status,Store::Status::Ok); }
    QCOMPARE(s.write(operation("overflow",512),[]{return true;}).status,Store::Status::Full);
    QCOMPARE(s.read().version,quint64(512)); QCOMPARE(s.lookup("op-0").status,Store::Status::Ok);
#else
    QSKIP("Unix-only storage");
#endif
}
void lockContention(){
#ifdef Q_OS_UNIX
    QTemporaryDir d(base()+"/business-store-XXXXXX");QVERIFY(d.isValid());QVERIFY(provision(d.path()));Store s(d.path(),"instance-1");const auto p=QFile::encodeName(d.path()+"/state.lock");int fd=open(p.constData(),O_RDWR);QVERIFY(fd>=0);QCOMPARE(flock(fd,LOCK_EX|LOCK_NB),0);QCOMPARE(s.write(operation(),[]{return true;}).status,Store::Status::Unavailable);flock(fd,LOCK_UN);close(fd);QCOMPARE(s.write(operation(),[]{return true;}).status,Store::Status::Ok);
#else
    QSKIP("Unix-only storage");
#endif
}
};
QTEST_GUILESS_MAIN(StoreTest)
#include "test_deployment_business_store.moc"
