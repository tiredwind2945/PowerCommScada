#include "powercommscada/identity/PasswordHasher.h"

#include <QHash>
#include <QTest>

using powercommscada::identity::IPasswordPepperProvider;
using powercommscada::identity::PasswordHashError;
using powercommscada::identity::PasswordHashPolicy;
using powercommscada::identity::PasswordHasher;
using powercommscada::identity::PasswordVerification;
using powercommscada::identity::StoredPasswordHash;

namespace {

class TestPepperProvider final : public IPasswordPepperProvider
{
public:
    QHash<QString, QByteArray> values;

    std::optional<QByteArray> resolve(QStringView pepperRef) const override
    {
        const auto found = values.constFind(pepperRef.toString());
        if (found == values.cend())
            return std::nullopt;
        return found.value();
    }
};

TestPepperProvider peppers()
{
    TestPepperProvider result;
    result.values.insert(QStringLiteral("identity.password.pepper.v1"),
                         QByteArrayLiteral("test-only-external-pepper-value"));
    result.values.insert(QStringLiteral("identity.password.pepper.v2"),
                         QByteArrayLiteral("rotated-test-only-pepper-value"));
    return result;
}

StoredPasswordHash supportedRecord()
{
    StoredPasswordHash record;
    record.algorithm = PasswordHasher::algorithmId();
    record.formatVersion = PasswordHasher::formatVersion();
    record.iterations = 600000;
    record.salt = QByteArray(16, 's');
    record.derivedKey = QByteArray(32, 'h');
    record.pepperRef = QStringLiteral("identity.password.pepper.v1");
    return record;
}

}  // namespace

class TestPasswordHasher : public QObject
{
    Q_OBJECT

private slots:
    void createsVersionedRecordAndVerifiesExactPassword();
    void failsClosedWhenPepperIsUnavailable();
    void rejectsWeakCreationPolicyAndMalformedRecords();
    void reportsRecordsThatNeedUpgrade();
};

void TestPasswordHasher::createsVersionedRecordAndVerifiesExactPassword()
{
    const TestPepperProvider provider = peppers();
    PasswordHasher hasher;

    const auto created = hasher.create(QStringLiteral("Case-Sensitive-密码"), provider);

    QVERIFY(created.succeeded());
    QCOMPARE(created.record->algorithm, PasswordHasher::algorithmId());
    QCOMPARE(created.record->formatVersion, PasswordHasher::formatVersion());
    QCOMPARE(created.record->iterations, 600000);
    QCOMPARE(created.record->salt.size(), 16);
    QCOMPARE(created.record->derivedKey.size(), 32);
    QCOMPARE(created.record->pepperRef, QStringLiteral("identity.password.pepper.v1"));

    QCOMPARE(hasher.verify(QStringLiteral("Case-Sensitive-密码"), *created.record, provider),
             PasswordVerification::Match);
    QCOMPARE(hasher.verify(QStringLiteral("case-sensitive-密码"), *created.record, provider),
             PasswordVerification::Mismatch);
    QCOMPARE(hasher.verify(QString(), *created.record, provider),
             PasswordVerification::InvalidPassword);
}

void TestPasswordHasher::failsClosedWhenPepperIsUnavailable()
{
    PasswordHasher hasher;
    const StoredPasswordHash record = supportedRecord();

    TestPepperProvider missing;
    QCOMPARE(hasher.verify(QStringLiteral("Valid-Password"), record, missing),
             PasswordVerification::PepperUnavailable);
    const auto notCreated = hasher.create(QStringLiteral("Valid-Password"), missing);
    QCOMPARE(notCreated.error, PasswordHashError::PepperUnavailable);
    QVERIFY(!notCreated.record.has_value());
}

void TestPasswordHasher::rejectsWeakCreationPolicyAndMalformedRecords()
{
    PasswordHashPolicy weakPolicy;
    weakPolicy.iterations = 1000;
    PasswordHasher weakHasher(weakPolicy);
    const auto weak = weakHasher.create(QStringLiteral("Valid-Password"), peppers());
    QCOMPARE(weak.error, PasswordHashError::InvalidPolicy);

    PasswordHasher hasher;
    StoredPasswordHash malformed;
    malformed.algorithm = QStringLiteral("sha256");
    malformed.formatVersion = 1;
    malformed.iterations = 1;
    malformed.salt = QByteArray(16, 's');
    malformed.derivedKey = QByteArray(32, 'h');
    malformed.pepperRef = QStringLiteral("identity.password.pepper.v1");
    QCOMPARE(hasher.verify(QStringLiteral("Valid-Password"), malformed, peppers()),
             PasswordVerification::UnsupportedRecord);
}

void TestPasswordHasher::reportsRecordsThatNeedUpgrade()
{
    PasswordHasher current;
    const StoredPasswordHash currentRecord = supportedRecord();
    QVERIFY(!current.needsRehash(currentRecord));

    StoredPasswordHash lowerCost = currentRecord;
    lowerCost.iterations = 599999;
    QVERIFY(current.needsRehash(lowerCost));

    PasswordHashPolicy rotatedPolicy;
    rotatedPolicy.pepperRef = QStringLiteral("identity.password.pepper.v2");
    PasswordHasher rotated(rotatedPolicy);
    QVERIFY(rotated.needsRehash(currentRecord));
}

QTEST_APPLESS_MAIN(TestPasswordHasher)

#include "test_password_hasher.moc"
