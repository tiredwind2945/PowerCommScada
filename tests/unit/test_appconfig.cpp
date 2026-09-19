#include "powercommscada/app/AppConfig.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

using powercommscada::app::AppConfig;
using powercommscada::app::AppConfigLoadResult;
using powercommscada::app::loadAppConfig;

namespace {

/// 把内容写入临时目录下的 server.json，返回其路径；写入失败返回空串。
QString writeConfigFile(const QTemporaryDir &dir, const QByteArray &content)
{
    const QString path = QDir(dir.path()).filePath(QStringLiteral("server.json"));

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return {};

    file.write(content);
    file.close();
    return path;
}

QString missingConfigPath(const QTemporaryDir &dir)
{
    return QDir(dir.path()).filePath(QStringLiteral("not-exists.json"));
}

}  // namespace

/// 覆盖 REQ-DB-04 的同类原则：配置不匹配时明确失败，不静默降级。
class TestAppConfig : public QObject
{
    Q_OBJECT

private slots:
    void defaultsListenOnLoopback();
    void missingFileIsReported();
    void invalidJsonIsReported();
    void nonObjectRootIsReported();
    void missingSchemaVersionIsReported();
    void wrongSchemaVersionTypeIsReported();
    void unsupportedSchemaVersionIsReported();
    void outOfRangePortIsReported();
    void wrongPortTypeIsReported();
    void invalidListenAddressIsReported();
    void validConfigIsLoaded();
    void failedLoadDoesNotExposePartialConfig();
};

void TestAppConfig::defaultsListenOnLoopback()
{
    const AppConfig config;

    QCOMPARE(config.schemaVersion, AppConfig::kSupportedSchemaVersion);
    QCOMPARE(config.http.listenAddress, QStringLiteral("127.0.0.1"));
    QCOMPARE(config.http.port, static_cast<quint16>(8080));
}

void TestAppConfig::missingFileIsReported()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const AppConfigLoadResult result = loadAppConfig(missingConfigPath(dir));

    QVERIFY(!result.ok());
    QVERIFY(result.errors.join(QLatin1Char('\n')).contains(QStringLiteral("不存在")));
}

void TestAppConfig::invalidJsonIsReported()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString path = writeConfigFile(dir, QByteArrayLiteral("{ \"schemaVersion\": "));
    QVERIFY(!path.isEmpty());

    const AppConfigLoadResult result = loadAppConfig(path);

    QVERIFY(!result.ok());
    QVERIFY(result.errors.join(QLatin1Char('\n')).contains(QStringLiteral("解析失败")));
}

void TestAppConfig::nonObjectRootIsReported()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString path = writeConfigFile(dir, QByteArrayLiteral("[1, 2, 3]"));
    QVERIFY(!path.isEmpty());

    const AppConfigLoadResult result = loadAppConfig(path);

    QVERIFY(!result.ok());
    QVERIFY(result.errors.join(QLatin1Char('\n')).contains(QStringLiteral("JSON 对象")));
}

void TestAppConfig::missingSchemaVersionIsReported()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString path = writeConfigFile(dir, QByteArrayLiteral(R"({"http": {"port": 8080}})"));
    QVERIFY(!path.isEmpty());

    const AppConfigLoadResult result = loadAppConfig(path);

    QVERIFY(!result.ok());
    QVERIFY(result.errors.join(QLatin1Char('\n')).contains(QStringLiteral("schemaVersion")));
}

void TestAppConfig::wrongSchemaVersionTypeIsReported()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString path =
        writeConfigFile(dir, QByteArrayLiteral(R"({"schemaVersion": "1"})"));
    QVERIFY(!path.isEmpty());

    const AppConfigLoadResult result = loadAppConfig(path);

    QVERIFY(!result.ok());
    QVERIFY(result.errors.join(QLatin1Char('\n')).contains(QStringLiteral("整数")));
}

void TestAppConfig::unsupportedSchemaVersionIsReported()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString path = writeConfigFile(dir, QByteArrayLiteral(R"({"schemaVersion": 99})"));
    QVERIFY(!path.isEmpty());

    const AppConfigLoadResult result = loadAppConfig(path);

    QVERIFY(!result.ok());
    QVERIFY(result.errors.join(QLatin1Char('\n')).contains(QStringLiteral("不支持")));
}

void TestAppConfig::outOfRangePortIsReported()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString path = writeConfigFile(
        dir, QByteArrayLiteral(R"({"schemaVersion": 1, "http": {"port": 70000}})"));
    QVERIFY(!path.isEmpty());

    const AppConfigLoadResult result = loadAppConfig(path);

    QVERIFY(!result.ok());
    QVERIFY(result.errors.join(QLatin1Char('\n')).contains(QStringLiteral("http.port")));
}

void TestAppConfig::wrongPortTypeIsReported()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString path = writeConfigFile(
        dir, QByteArrayLiteral(R"({"schemaVersion": 1, "http": {"port": "8080"}})"));
    QVERIFY(!path.isEmpty());

    const AppConfigLoadResult result = loadAppConfig(path);

    QVERIFY(!result.ok());
    QVERIFY(result.errors.join(QLatin1Char('\n')).contains(QStringLiteral("http.port")));
}

void TestAppConfig::invalidListenAddressIsReported()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString path = writeConfigFile(
        dir,
        QByteArrayLiteral(
            R"({"schemaVersion": 1, "http": {"listenAddress": "999.999.999.999"}})"));
    QVERIFY(!path.isEmpty());

    const AppConfigLoadResult result = loadAppConfig(path);

    QVERIFY(!result.ok());
    QVERIFY(result.errors.join(QLatin1Char('\n')).contains(QStringLiteral("listenAddress")));
}

void TestAppConfig::validConfigIsLoaded()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString path = writeConfigFile(
        dir,
        QByteArrayLiteral(
            R"({"schemaVersion": 1, "http": {"listenAddress": "0.0.0.0", "port": 9000}})"));
    QVERIFY(!path.isEmpty());

    const AppConfigLoadResult result = loadAppConfig(path);

    QVERIFY2(result.ok(), qPrintable(result.errors.join(QLatin1Char('\n'))));
    QCOMPARE(result.config.schemaVersion, 1);
    QCOMPARE(result.config.http.listenAddress, QStringLiteral("0.0.0.0"));
    QCOMPARE(result.config.http.port, static_cast<quint16>(9000));
}

void TestAppConfig::failedLoadDoesNotExposePartialConfig()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    // 监听地址合法、端口越界：失败时不得把已解析的地址当作生效配置暴露出去。
    const QString path = writeConfigFile(
        dir,
        QByteArrayLiteral(
            R"({"schemaVersion": 1, "http": {"listenAddress": "0.0.0.0", "port": 70000}})"));
    QVERIFY(!path.isEmpty());

    const AppConfigLoadResult result = loadAppConfig(path);

    QVERIFY(!result.ok());
    QCOMPARE(result.config.http.listenAddress, QStringLiteral("127.0.0.1"));
    QCOMPARE(result.config.http.port, static_cast<quint16>(8080));
}

QTEST_APPLESS_MAIN(TestAppConfig)

#include "test_appconfig.moc"
