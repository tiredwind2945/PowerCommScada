#include "powercommscada/identity/IdentityAccount.h"
#include "powercommscada/identity/PasswordHasher.h"
#include "powercommscada/project/IdentityPackageCodec.h"
#include "powercommscada/project/ReferenceRewriteMap.h"

#include <QTest>

using powercommscada::identity::LoginIdentityRecord;
using powercommscada::identity::PasswordHasher;
using powercommscada::identity::StoredPasswordHash;
using powercommscada::identity::UserAccount;
using powercommscada::identity::normalizeUsername;
using powercommscada::identity::validateUserAccount;
using powercommscada::project::IdentityPackageCodec;
using powercommscada::project::IdentityPackageExportMode;
using powercommscada::project::IdentityPackageImportMode;
using powercommscada::project::IdentityPackageRecord;
using powercommscada::project::PackageCoverage;
using powercommscada::project::ReferenceRewriteMap;

namespace {

UserAccount storedUser()
{
    const QDateTime created = QDateTime::fromString(
        QStringLiteral("2026-09-22T01:02:03.004Z"), Qt::ISODateWithMs);
    return UserAccount{
        QStringLiteral("user-001"),
        QStringLiteral("运维Admin"),
        normalizeUsername(QStringLiteral("运维Admin")),
        QStringLiteral("值班管理员"),
        true,
        false,
        7,
        3,
        created,
        created.addSecs(10),
    };
}

StoredPasswordHash passwordRecord()
{
    return StoredPasswordHash{
        PasswordHasher::algorithmId(),
        PasswordHasher::formatVersion(),
        600000,
        QByteArray(16, 's'),
        QByteArray(32, 'h'),
        QStringLiteral("identity.password.pepper.v1"),
    };
}

}  // namespace

class TestIdentityAccount : public QObject
{
    Q_OBJECT

private slots:
    void normalizesUnicodeUsernameButNotPasswordData();
    void rejectsInconsistentOrControlCharacterUsernames();
    void sensitivePackageRoundTripsWithinSameIdentityDomain();
    void sanitizedAndCrossDomainImportsAreDisabled();
};

void TestIdentityAccount::normalizesUnicodeUsernameButNotPasswordData()
{
    QCOMPARE(normalizeUsername(QStringLiteral("  ＥＰＡＣＳ  ")),
             QStringLiteral("epacs"));

    const UserAccount user = storedUser();
    QString error;
    QVERIFY2(validateUserAccount(user, &error), qPrintable(error));
}

void TestIdentityAccount::rejectsInconsistentOrControlCharacterUsernames()
{
    UserAccount inconsistent = storedUser();
    inconsistent.normalizedUsername = QStringLiteral("different");
    QString error;
    QVERIFY(!validateUserAccount(inconsistent, &error));
    QVERIFY(error.contains(QStringLiteral("规范化")));

    UserAccount control = storedUser();
    control.username = QStringLiteral("operator\nroot");
    control.normalizedUsername = normalizeUsername(control.username);
    QVERIFY(!validateUserAccount(control, &error));
    QVERIFY(error.contains(QStringLiteral("控制字符")));
}

void TestIdentityAccount::sensitivePackageRoundTripsWithinSameIdentityDomain()
{
    const IdentityPackageRecord source{storedUser(), passwordRecord()};
    QString error;
    const QByteArray payload = IdentityPackageCodec::encode(
        source, IdentityPackageExportMode::EncryptedSensitive, &error);
    QVERIFY2(!payload.isEmpty(), qPrintable(error));

    IdentityPackageRecord restored;
    QVERIFY2(IdentityPackageCodec::decode(
                 payload, IdentityPackageImportMode::SameIdentityDomainRestore,
                 {}, &restored, &error),
             qPrintable(error));
    QVERIFY(restored.user == source.user);
    QVERIFY(restored.password.has_value());
    QCOMPARE(restored.password->algorithm, source.password->algorithm);
    QCOMPARE(restored.password->salt, source.password->salt);
    QCOMPARE(restored.password->derivedKey, source.password->derivedKey);
    QCOMPARE(restored.password->pepperRef, source.password->pepperRef);

    const auto descriptor = IdentityPackageCodec::descriptor();
    QCOMPARE(descriptor.participantId, QStringLiteral("identity.accounts"));
    QVERIFY(descriptor.coverage.contains(PackageCoverage::FullProject));
    QVERIFY(descriptor.coverage.contains(PackageCoverage::FullBackup));
}

void TestIdentityAccount::sanitizedAndCrossDomainImportsAreDisabled()
{
    const IdentityPackageRecord source{storedUser(), passwordRecord()};
    QString error;
    const QByteArray sanitized = IdentityPackageCodec::encode(
        source, IdentityPackageExportMode::SanitizedTemplate, &error);
    QVERIFY2(!sanitized.isEmpty(), qPrintable(error));

    IdentityPackageRecord rejected;
    QVERIFY(!IdentityPackageCodec::decode(
        sanitized, IdentityPackageImportMode::SameIdentityDomainRestore,
        {}, &rejected, &error));
    QVERIFY(error.contains(QStringLiteral("不能缺少密码摘要")));

    ReferenceRewriteMap rewrites;
    QVERIFY(rewrites.add(QStringLiteral("user"), QStringLiteral("user-001"),
                         QStringLiteral("user-clone-001")));
    IdentityPackageRecord cloned;
    QVERIFY2(IdentityPackageCodec::decode(
                 sanitized, IdentityPackageImportMode::Clone, rewrites,
                 &cloned, &error),
             qPrintable(error));
    QCOMPARE(cloned.user.userId, QStringLiteral("user-clone-001"));
    QVERIFY(!cloned.user.enabled);
    QVERIFY(cloned.user.passwordChangeRequired);
    QCOMPARE(cloned.user.authzVersion, quint64{1});
    QCOMPARE(cloned.user.rowVersion, quint64{1});
    QVERIFY(!cloned.password.has_value());
}

QTEST_APPLESS_MAIN(TestIdentityAccount)

#include "test_identity_account.moc"
