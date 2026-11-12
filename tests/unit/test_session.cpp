#include "powercommscada/identity/Session.h"

#include <QTest>

using powercommscada::identity::IssuedSession;
using powercommscada::identity::SessionRecord;
using powercommscada::identity::SessionState;
using powercommscada::identity::SessionTokenService;
using powercommscada::identity::UserAccount;
using powercommscada::identity::normalizeUsername;
using powercommscada::identity::validateSessionRecord;

namespace {

const QDateTime kNow = QDateTime::fromString(
    QStringLiteral("2026-09-22T08:00:00.000Z"), Qt::ISODateWithMs);

UserAccount user()
{
    return UserAccount{
        QStringLiteral("user-001"),
        QStringLiteral("epacs"),
        normalizeUsername(QStringLiteral("epacs")),
        QStringLiteral("系统管理员"),
        true,
        false,
        7,
        2,
        kNow.addDays(-1),
        kNow.addSecs(-10),
    };
}

IssuedSession issueSession()
{
    const auto issued = SessionTokenService{}.issue(user(), kNow);
    Q_ASSERT(issued.has_value());
    return *issued;
}

}  // namespace

class TestSession : public QObject
{
    Q_OBJECT

private slots:
    void issuesOpaqueUniqueTokensAndStoresOnlyDigest();
    void rejectsNonCanonicalTokensAndInvalidRecords();
    void evaluatesRevocationExpiryAndAuthorizationVersion();
    void capsIdleRenewalAtAbsoluteExpiry();
    void sessionsAreExplicitlyExcludedFromPackageRestore();
};

void TestSession::issuesOpaqueUniqueTokensAndStoresOnlyDigest()
{
    const SessionTokenService service;
    const auto first = service.issue(user(), kNow);
    const auto second = service.issue(user(), kNow);
    QVERIFY(first.has_value());
    QVERIFY(second.has_value());
    QCOMPARE(first->rawToken.size(), 43);
    QCOMPARE(first->record.tokenHash.size(), 32);
    QVERIFY(first->rawToken != second->rawToken);
    QVERIFY(first->record.tokenHash != second->record.tokenHash);
    QCOMPARE(SessionTokenService::hashToken(first->rawToken),
             std::optional<QByteArray>(first->record.tokenHash));
    QVERIFY(!first->record.sessionId.contains(first->rawToken));
    QCOMPARE(first->record.idleExpiresAtUtc, first->record.absoluteExpiresAtUtc);
    QCOMPARE(first->record.absoluteExpiresAtUtc.date(), QDate(9999, 12, 31));
    QCOMPARE(first->record.authzVersionAtIssue, quint64{7});
}

void TestSession::rejectsNonCanonicalTokensAndInvalidRecords()
{
    const IssuedSession issued = issueSession();
    QVERIFY(!SessionTokenService::hashToken(QStringView{}).has_value());
    QVERIFY(!SessionTokenService::hashToken(issued.rawToken + QStringLiteral("=")).has_value());
    QVERIFY(!SessionTokenService::hashToken(issued.rawToken.left(42)).has_value());
    QString invalidAlphabet = issued.rawToken;
    invalidAlphabet[0] = u'+';
    QVERIFY(!SessionTokenService::hashToken(invalidAlphabet).has_value());

    SessionRecord invalid = issued.record;
    invalid.revokeReason = QStringLiteral("logout\nforged");
    invalid.revokedAtUtc = kNow.addSecs(1);
    QString error;
    QVERIFY(!validateSessionRecord(invalid, &error));
    QVERIFY(error.contains(QStringLiteral("撤销")));
}

void TestSession::evaluatesRevocationExpiryAndAuthorizationVersion()
{
    const SessionTokenService service;
    const IssuedSession issued = issueSession();
    UserAccount currentUser = user();
    QCOMPARE(service.evaluate(issued.record, currentUser, kNow.addSecs(1)),
             SessionState::Active);

    currentUser.authzVersion += 1;
    QCOMPARE(service.evaluate(issued.record, currentUser, kNow.addSecs(1)),
             SessionState::AuthzChanged);
    currentUser = user();
    currentUser.enabled = false;
    QCOMPARE(service.evaluate(issued.record, currentUser, kNow.addSecs(1)),
             SessionState::UserDisabled);

    currentUser = user();
    QCOMPARE(service.evaluate(issued.record, currentUser, kNow.addYears(10)),
             SessionState::Active);
    SessionRecord oldSession = issued.record;
    oldSession.idleExpiresAtUtc = kNow.addSecs(30 * 60);
    oldSession.absoluteExpiresAtUtc = kNow.addSecs(8 * 60 * 60);
    QCOMPARE(service.evaluate(oldSession, currentUser, oldSession.idleExpiresAtUtc),
             SessionState::IdleExpired);
    QCOMPARE(service.evaluate(oldSession, currentUser, oldSession.absoluteExpiresAtUtc),
             SessionState::AbsoluteExpired);

    SessionRecord revoked = issued.record;
    revoked.revokedAtUtc = kNow.addSecs(1);
    revoked.revokeReason = QStringLiteral("logout");
    QCOMPARE(service.evaluate(revoked, currentUser, kNow.addSecs(2)),
             SessionState::Revoked);
}

void TestSession::capsIdleRenewalAtAbsoluteExpiry()
{
    const SessionTokenService service;
    const SessionRecord session = issueSession().record;
    QCOMPARE(service.nextIdleExpiry(session, kNow.addYears(10)),
             session.absoluteExpiresAtUtc);
    SessionRecord oldSession = session;
    oldSession.idleExpiresAtUtc = kNow.addSecs(30 * 60);
    oldSession.absoluteExpiresAtUtc = kNow.addSecs(8 * 60 * 60);
    QCOMPARE(service.nextIdleExpiry(oldSession, kNow.addSecs(20 * 60)),
             session.absoluteExpiresAtUtc);
    QVERIFY(!service.nextIdleExpiry(oldSession, oldSession.idleExpiresAtUtc).isValid());
    QVERIFY(!service.nextIdleExpiry(session,
                                    session.lastActivityAtUtc.addSecs(-1)).isValid());
}

void TestSession::sessionsAreExplicitlyExcludedFromPackageRestore()
{
    QVERIFY(!SessionRecord::RestorableFromPackage);
}

QTEST_APPLESS_MAIN(TestSession)

#include "test_session.moc"
