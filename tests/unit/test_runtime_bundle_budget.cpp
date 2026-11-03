#include <powercomm/forwardwire/RuntimeBundleBudget.h>
#include <QTest>
#include <thread>
#include <vector>
using namespace PowerComm::ForwardWire;
class TestRuntimeBundleBudget final:public QObject {
    Q_OBJECT
private slots:
    void sharedLifetimeAndCrossNodeIdentity(){
        RuntimeBundleBudget node(100,2),other(100,2);QVERIFY(node.valid());QVERIFY(!RuntimeBundleBudget(0).valid());
        auto validation=node.tryAcquire(60);QVERIFY(validation);QVERIFY(node.owns(validation));QVERIFY(!other.owns(validation));
        auto authorized=validation;auto tls=authorized;validation.reset();authorized.reset();
        QCOMPARE(node.snapshot().bytes,qsizetype(60));QVERIFY(!node.tryAcquire(41));
        auto second=node.tryAcquire(40);QVERIFY(second);QCOMPARE(node.snapshot().bytes,qsizetype(100));QVERIFY(!node.tryAcquire(1));
        tls.reset();QCOMPARE(node.snapshot().bytes,qsizetype(40));second.reset();QCOMPARE(node.snapshot().bytes,qsizetype(0));QCOMPARE(node.snapshot().leases,qsizetype(0));
    }
    void concurrentReservationNeverExceedsBudget(){
        RuntimeBundleBudget budget(1024,128);std::vector<std::thread> threads;
        for(int i=0;i<32;++i)threads.emplace_back([&]{for(int n=0;n<1000;++n){auto lease=budget.tryAcquire(256);if(lease)Q_ASSERT(budget.snapshot().bytes<=1024);}});
        for(auto &thread:threads)thread.join();QCOMPARE(budget.snapshot().bytes,qsizetype(0));QCOMPARE(budget.snapshot().leases,qsizetype(0));
    }
};
QTEST_GUILESS_MAIN(TestRuntimeBundleBudget)
#include "test_runtime_bundle_budget.moc"
