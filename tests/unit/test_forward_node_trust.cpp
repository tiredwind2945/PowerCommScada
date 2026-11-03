#include "powercommscada/identity/ForwardNodeTrust.h"
#include <QtTest>
using namespace powercommscada;
namespace {
class Fake final : public identity::IForwardNodeTrustRepository {
public:
    int writes = 0;
    persistence::DbResult<std::optional<identity::ForwardNodeCredential>> find(QStringView) override {
        return persistence::DbResult<std::optional<identity::ForwardNodeCredential>>::success(std::nullopt);
    }
    persistence::DbResult<identity::ForwardNodeCredential> replace(const identity::ForwardNodeMutation &m) override {
        ++writes; return persistence::DbResult<identity::ForwardNodeCredential>::success(m.desired);
    }
};
class TestForwardNodeTrust : public QObject {
    Q_OBJECT
private slots:
    void mutationRequiresFenceAndRechecksAuthorization() {
        Fake repo; identity::ForwardNodeMutation mutation;
        identity::ForwardNodeTrustService missing(repo, {}, [] { return true; });
        QVERIFY(!missing.replace(mutation)); QCOMPARE(repo.writes, 0);
        bool allowed = true, leaseHeld = false;
        auto lease = std::shared_ptr<void>(reinterpret_cast<void *>(quintptr(1)), [&](void *) { leaseHeld = false; });
        identity::ForwardNodeTrustService revoked(repo, [&] { leaseHeld = true; allowed = false; return lease; }, [&] { return allowed; });
        QVERIFY(!revoked.replace(mutation)); QCOMPARE(repo.writes, 0);
        allowed = true;
        identity::ForwardNodeTrustService authorized(repo, [&] { leaseHeld = true; return lease; }, [&] { return allowed; });
        QVERIFY(authorized.replace(mutation)); QCOMPARE(repo.writes, 1); QVERIFY(leaseHeld);
        lease.reset(); QVERIFY(!leaseHeld);
    }
};
}
QTEST_MAIN(TestForwardNodeTrust)
#include "test_forward_node_trust.moc"
