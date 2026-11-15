#include "powercommscada/app/ForwardNodeTrustRuntime.h"
#include <QMutexLocker>
#include <QSemaphore>
#include <QSignalSpy>
#include <QScopeGuard>
#include <QtTest>
#include <future>

using namespace powercommscada;
namespace {
struct Backend {
    QMutex mutex;
    identity::ForwardNodeCredential credential;
    bool fail=false, block=false;
    std::atomic_int created{0},destroyed{0};std::atomic_bool wrongOwner{false};
    QSemaphore entered, proceed;
    Backend() {
        credential.nodeId="node-1"; credential.machineIdentityId="machine-1";
        credential.certificateSha256=QString(64,'a'); credential.enabled=credential.managed=true;
        credential.rowVersion=credential.authzVersion=1; credential.grants={{"project-1",true,1}};
    }
};
class Repository final : public identity::IForwardNodeTrustRepository {
public:
    explicit Repository(std::shared_ptr<Backend> b):backend(std::move(b)),owner(QThread::currentThread()){++backend->created;}
    ~Repository() override {if(owner!=QThread::currentThread())backend->wrongOwner=true;++backend->destroyed;}
    persistence::DbResult<std::optional<identity::ForwardNodeCredential>> find(QStringView) override {
        using Result=persistence::DbResult<std::optional<identity::ForwardNodeCredential>>;
        QMutexLocker lock(&backend->mutex);
        auto credential=backend->credential;
        const bool block=backend->block; backend->block=false;
        const bool fail=backend->fail;
        lock.unlock();
        if(block){backend->entered.release();backend->proceed.acquire();}
        if(fail)return Result::failure({persistence::DbErrorCode::Unavailable,"unavailable","TEST",false});
        return Result::success(credential);
    }
    persistence::DbResult<identity::ForwardNodeCredential> replace(const identity::ForwardNodeMutation &m) override {
        QMutexLocker lock(&backend->mutex);backend->credential=m.desired;
        return persistence::DbResult<identity::ForwardNodeCredential>::success(m.desired);
    }
    std::shared_ptr<Backend> backend;
    QThread *owner;
};
struct Fixture {
    std::shared_ptr<Backend> backend=std::make_shared<Backend>();
    std::shared_ptr<identity::AuthorizationLeaseProof> lease=std::make_shared<identity::AuthorizationLeaseProof>();
    QTimer renewal;
    std::unique_ptr<app::ForwardNodeTrustRuntime> runtime;
    Fixture() {
        lease->beginEpoch(); lease->renew();
        renewal.setInterval(200); QObject::connect(&renewal,&QTimer::timeout,[this]{lease->renew();}); renewal.start();
        runtime=std::make_unique<app::ForwardNodeTrustRuntime>([b=backend]{return std::make_unique<Repository>(b);},
            QList<app::AppConfig::ForwardIngressSettings::Registration>{{QByteArray(64,'a'),"node-1","machine-1",{"project-1"}}},lease);
    }
    bool allowed(const transport::OutboundGuard &g) { bool ran=false;return g([&]{ran=true;})&&ran; }
};
class Test : public QObject {
    Q_OBJECT
private slots:
    void keepsOneWorkerConnectionWhileReadingFreshTrust() {
        Fixture f;QVERIFY(f.runtime->start());QSignalSpy refreshed(f.runtime.get(),&app::ForwardNodeTrustRuntime::refreshed);
        QTRY_VERIFY(refreshed.count()>=3);QCOMPARE(f.backend->created.load(),1);
        {QMutexLocker lock(&f.backend->mutex);f.backend->credential.enabled=false;}
        QTRY_VERIFY(!f.allowed(f.runtime->guard(u"node-1")));
        QCOMPARE(f.backend->created.load(),1);f.runtime->stop();
        QCOMPARE(f.backend->destroyed.load(),1);QVERIFY(!f.backend->wrongOwner.load());
    }
    void renewRevokeAndRecover() {
        Fixture f; QVERIFY(f.runtime->start()); auto old=f.runtime->guard(u"node-1");
        QVERIFY(f.allowed(old)); QVERIFY(!f.allowed(f.runtime->guard(u"missing")));
        QSignalSpy refreshed(f.runtime.get(),&app::ForwardNodeTrustRuntime::refreshed);
        QTRY_VERIFY(refreshed.count()>0); QVERIFY(f.allowed(old));
        {QMutexLocker lock(&f.backend->mutex);f.backend->credential.enabled=false;++f.backend->credential.authzVersion;}
        QTRY_VERIFY(!f.allowed(old));
        QVERIFY(!f.allowed(f.runtime->guard(u"node-1")));
        {QMutexLocker lock(&f.backend->mutex);f.backend->credential.enabled=true;++f.backend->credential.authzVersion;}
        QTRY_VERIFY(f.allowed(f.runtime->guard(u"node-1")));
        QVERIFY(!f.allowed(old));
        auto current=f.runtime->guard(u"node-1");
        {QMutexLocker lock(&f.backend->mutex);f.backend->fail=true;}
        QTRY_VERIFY(!f.allowed(current));
        {QMutexLocker lock(&f.backend->mutex);f.backend->fail=false;}
        QTRY_VERIFY(f.allowed(f.runtime->guard(u"node-1"))); QVERIFY(!f.allowed(current));
        auto beforeStop=f.runtime->guard(u"node-1");f.runtime->stop();QVERIFY(!f.allowed(beforeStop));
        QVERIFY(f.runtime->start());QVERIFY(!f.allowed(beforeStop));QVERIFY(f.allowed(f.runtime->guard(u"node-1")));
    }
    void rejectsMismatchedAuthority_data() {
        QTest::addColumn<int>("kind");for(int i=0;i<7;++i)QTest::newRow(qPrintable(QString::number(i)))<<i;
    }
    void rejectsMismatchedAuthority() {
        QFETCH(int,kind);Fixture f;
        auto &c=f.backend->credential;
        if(kind==0)c.machineIdentityId="other";
        if(kind==1)c.certificateSha256=QString(64,'b');
        if(kind==2)c.managed=false;
        if(kind==3)c.grants[0].enabled=false;
        if(kind==4)c.grants[0].projectId="other";
        if(kind==5)c.rowVersion=0;
        if(kind==6)c.grants.append(c.grants[0]);
        QCOMPARE(f.runtime->start(),kind<5);QVERIFY(!f.allowed(f.runtime->guard(u"node-1")));
    }
    void mutationDiscardsInflightReadAndSerializesHandoff() {
        Fixture f;QVERIFY(f.runtime->start());auto old=f.runtime->guard(u"node-1");
        const auto release=qScopeGuard([&]{f.backend->proceed.release();});
        {QMutexLocker lock(&f.backend->mutex);f.backend->block=true;}
        QTRY_VERIFY(f.backend->entered.available()>0);f.backend->entered.acquire();
        auto fence=f.runtime->authorizationMutation();QVERIFY(fence);QVERIFY(!f.allowed(old));
        f.backend->proceed.release();QTest::qWait(350);
        QVERIFY(!f.allowed(f.runtime->guard(u"node-1")));
        fence.reset();QTRY_VERIFY(f.allowed(f.runtime->guard(u"node-1")));QVERIFY(!f.allowed(old));
        auto current=f.runtime->guard(u"node-1");
        QSemaphore inside,leave;
        auto handoff=std::async(std::launch::async,[&]{return current([&]{inside.release();leave.acquire();});});
        QVERIFY(inside.tryAcquire(1,1000));
        auto mutation=std::async(std::launch::async,[&]{return f.runtime->authorizationMutation();});
        QCOMPARE(mutation.wait_for(std::chrono::milliseconds(30)),std::future_status::timeout);
        leave.release();QVERIFY(handoff.get());auto token=mutation.get();QVERIFY(token);QVERIFY(!f.allowed(current));
    }
    void stalledReadAndLeaseLossCloseWithoutEventLoop() {
        Fixture f;QVERIFY(f.runtime->start());auto guard=f.runtime->guard(u"node-1");
        // No event processing: neither polling nor the renewal timer runs.
        QThread::msleep(identity::AuthorizationLeaseProof::LifetimeMilliseconds+20);
        QVERIFY(!f.allowed(guard));QVERIFY(!f.lease->renew());
        QVERIFY(!f.runtime->authorizationMutation());
        QVERIFY(!f.runtime->start());
    }
};
}
QTEST_GUILESS_MAIN(Test)
#include "test_forward_node_trust_runtime.moc"
