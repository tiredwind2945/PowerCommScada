#include "powercommscada/app/SecretProvider.h"

#include <QTest>

using namespace powercommscada;

class TestSecretProvider : public QObject
{
    Q_OBJECT

private slots:
    void rejectsMalformedAndMissingReferences();
    void resolvesPresentSecret();
};

void TestSecretProvider::rejectsMalformedAndMissingReferences()
{
    app::EnvironmentSecretProvider provider;
    QCOMPARE(provider.resolve(QStringLiteral("POWERCOMMSCADA_SECRET")).error,
             app::SecretResolveError::InvalidReference);
    QCOMPARE(provider.resolve(QStringLiteral("env:BAD-NAME")).error,
             app::SecretResolveError::InvalidReference);

    const QByteArray name = QByteArrayLiteral(
        "POWERCOMMSCADA_UNIT_SECRET_PROVIDER_MISSING_7F3B");
    qunsetenv(name.constData());
    QCOMPARE(provider.resolve(QStringLiteral(
                 "env:POWERCOMMSCADA_UNIT_SECRET_PROVIDER_MISSING_7F3B"))
                 .error,
             app::SecretResolveError::Missing);
}

void TestSecretProvider::resolvesPresentSecret()
{
    const QByteArray name = QByteArrayLiteral(
        "POWERCOMMSCADA_UNIT_SECRET_PROVIDER_VALUE_7F3B");
    const QString reference = QStringLiteral(
        "env:POWERCOMMSCADA_UNIT_SECRET_PROVIDER_VALUE_7F3B");
    app::EnvironmentSecretProvider provider;

    QVERIFY(qputenv(name.constData(), QByteArrayLiteral("not-logged-secret")));
    auto present = provider.resolve(reference);
    QVERIFY(present.succeeded());
    QCOMPARE(present.value->bytes(), QByteArrayView("not-logged-secret"));
    qunsetenv(name.constData());
}

QTEST_APPLESS_MAIN(TestSecretProvider)

#include "test_secret_provider.moc"
