#include "powercommscada/integration/forward/ForwardTlsSession.h"

#include <QCryptographicHash>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QProcess>
#include <QSslCertificate>
#include <QSslKey>
#include <QSslSocket>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QtEndian>

#include <algorithm>

using namespace powercommscada::integration::forward_;
using powercommscada::transport::QtTlsFrameServer;

namespace {

bool certificate(const QString &directory, const QString &name)
{
    QProcess process;
    process.setWorkingDirectory(directory);
    process.start(QStringLiteral("openssl"), {
        QStringLiteral("req"), QStringLiteral("-x509"),
        QStringLiteral("-newkey"), QStringLiteral("rsa:2048"),
        QStringLiteral("-nodes"), QStringLiteral("-days"), QStringLiteral("1"),
        QStringLiteral("-keyout"), name + QStringLiteral(".key"),
        QStringLiteral("-out"), name + QStringLiteral(".crt"),
        QStringLiteral("-subj"), QStringLiteral("/CN=") + name,
        QStringLiteral("-addext"), QStringLiteral("subjectAltName=DNS:localhost"),
    });
    return process.waitForFinished(10000) && process.exitCode() == 0;
}

QSslCertificate cert(const QString &directory, const QString &name)
{
    const auto all = QSslCertificate::fromPath(
        directory + u"/" + name + u".crt", QSsl::Pem);
    return all.isEmpty() ? QSslCertificate{} : all.first();
}

QSslKey key(const QString &directory, const QString &name)
{
    QFile file(directory + u"/" + name + u".key");
    if (!file.open(QIODevice::ReadOnly)) return {};
    return QSslKey(file.readAll(), QSsl::Rsa, QSsl::Pem);
}

QSslConfiguration configuration(const QString &directory, const QString &name,
                                const QList<QSslCertificate> &trusted)
{
    auto result = QSslConfiguration::defaultConfiguration();
    result.setProtocol(QSsl::TlsV1_3OrLater);
    result.setLocalCertificate(cert(directory, name));
    result.setPrivateKey(key(directory, name));
    result.setCaCertificates(trusted);
    result.setPeerVerifyMode(QSslSocket::VerifyPeer);
    return result;
}

QByteArray frame(QByteArrayView payload)
{
    QByteArray result(payload.size() + 4, Qt::Uninitialized);
    qToBigEndian<quint32>(quint32(payload.size()),
                          reinterpret_cast<uchar *>(result.data()));
    std::copy(payload.begin(), payload.end(), result.data() + 4);
    return result;
}

QByteArray hello(bool wrongIdentity = false)
{
    QFile file(QStringLiteral(FORWARD_CONTRACT_DIR "/examples/forward-hello.json"));
    if (!file.open(QIODevice::ReadOnly)) return {};
    QJsonObject object = QJsonDocument::fromJson(file.readAll()).object();
    if (wrongIdentity)
        object.insert(QStringLiteral("machineIdentityId"),
                      QStringLiteral("machine-other"));
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

QByteArray fixture(const char *name)
{
    QFile file(QString::fromLatin1(FORWARD_CONTRACT_DIR)
               + QStringLiteral("/examples/") + QString::fromLatin1(name)
               + QStringLiteral(".json"));
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

QByteArray takeFrame(QSslSocket *socket, QByteArray *buffer)
{
    for (int i = 0; i < 500; ++i) {
        *buffer += socket->readAll();
        if (buffer->size() >= 4) {
            const quint32 count = qFromBigEndian<quint32>(
                reinterpret_cast<const uchar *>(buffer->constData()));
            if (buffer->size() >= qsizetype(count) + 4) {
                const QByteArray payload = buffer->mid(4, count);
                buffer->remove(0, count + 4);
                return payload;
            }
        }
        QTest::qWait(10);
    }
    return {};
}

TrustedForwardPeer trustedPeer()
{
    TrustedForwardPeer result;
    result.registration = {QStringLiteral("node-1"), QStringLiteral("machine-1"),
                           true, true, {QStringLiteral("project-a")}};
    result.trustedConfigRevisions.insert(QStringLiteral("project-a"),
                                          QString{});
    return result;
}

} // namespace

class TestForwardTlsSession : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase();
    void authenticatesCertificateAndAdmitsHello();
    void rejectsWrongClaimAndUnknownCertificate();

private:
    QTemporaryDir m_directory;
};

void TestForwardTlsSession::initTestCase()
{
    QVERIFY(m_directory.isValid());
    if (!QSslSocket::supportsSsl()
        || QStandardPaths::findExecutable(QStringLiteral("openssl")).isEmpty())
        QSKIP("TLS backend or OpenSSL CLI unavailable; real TLS test pending");
    QVERIFY(certificate(m_directory.path(), QStringLiteral("localhost")));
    QVERIFY(certificate(m_directory.path(), QStringLiteral("client")));
    QVERIFY(certificate(m_directory.path(), QStringLiteral("unknown")));
}

void TestForwardTlsSession::authenticatesCertificateAndAdmitsHello()
{
    const auto clientCert = cert(m_directory.path(), QStringLiteral("client"));
    const QByteArray allowedFingerprint = QCryptographicHash::hash(
        clientCert.toDer(), QCryptographicHash::Sha256).toHex();
    QtTlsFrameServer server;
    const auto serverConfig = configuration(
        m_directory.path(), QStringLiteral("localhost"),
        {clientCert, cert(m_directory.path(), QStringLiteral("unknown"))});
    QVERIFY(server.listen(QHostAddress::LocalHost, 0, serverConfig));
    QPointer<ForwardTlsSession> session;
    bool admitted = false;
    int acceptedConnections = 0;
    int resultCount = 0;
    ForwardConfigPhase lastPhase = ForwardConfigPhase::Rejected;
    QObject::connect(&server, &QtTlsFrameServer::peerConnected, &server,
                     [&](auto *connection) {
        ++acceptedConnections;
        session = new ForwardTlsSession(connection,
            [allowedFingerprint](QByteArrayView fingerprint)
                -> std::optional<TrustedForwardPeer> {
                if (fingerprint != allowedFingerprint) return std::nullopt;
                return trustedPeer();
            }, 7, &server);
        QObject::connect(session, &ForwardTlsSession::admitted,
                         &server, [&] { admitted = true; });
        QObject::connect(session, &ForwardTlsSession::configResultReceived,
                         &server, [&](const ForwardConfigResult &result) {
            ++resultCount;
            lastPhase = result.phase;
        });
    });
    QSslSocket client;
    client.setSslConfiguration(configuration(m_directory.path(),
        QStringLiteral("client"),
        {cert(m_directory.path(), QStringLiteral("localhost"))}));
    client.connectToHostEncrypted(QStringLiteral("127.0.0.1"), server.serverPort(),
                                  QStringLiteral("localhost"));
    QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(), 5000);
    QVERIFY(!hello().isEmpty());
    QCOMPARE(client.write(frame(hello())), frame(hello()).size());
    QTRY_VERIFY_WITH_TIMEOUT(acceptedConnections > 0, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(admitted, 5000);
    QVERIFY(session && session->welcome());
    QCOMPARE(session->welcome()->sessionEpoch, quint64(7));
    QByteArray received;
    const QByteArray welcome = takeFrame(&client, &received);
    QVERIFY(!welcome.isEmpty());
    QCOMPARE(QJsonDocument::fromJson(welcome).object()
                 .value(QStringLiteral("messageType")),
             QJsonValue(QStringLiteral("ForwardWelcome")));

    PrepareForwardConfig prepare;
    prepare.context = {QStringLiteral("project-a"), QStringLiteral("node-1"),
                       QStringLiteral("instance-1"), 7,
                       QStringLiteral("publication-1"), QStringLiteral("revision-4"),
                       QCryptographicHash::hash(QByteArrayLiteral("{}"),
                                                QCryptographicHash::Sha256).toHex()};
    prepare.initiatedBy = QStringLiteral("user-1");
    prepare.projectModelJson = QByteArrayLiteral("{}");
    auto wrongBaseline = prepare;
    wrongBaseline.expectedActualRevision = QStringLiteral("revision-old");
    QVERIFY(!session->sendPrepare(wrongBaseline));
    QVERIFY(session->sendPrepare(prepare));
    QCOMPARE(QJsonDocument::fromJson(takeFrame(&client, &received)).object()
                 .value(QStringLiteral("messageType")),
             QJsonValue(QStringLiteral("PrepareConfig")));
    const QByteArray prepared = fixture("config-result-prepared");
    QVERIFY(!prepared.isEmpty());
    client.write(frame(prepared));
    QTRY_COMPARE_WITH_TIMEOUT(resultCount, 1, 5000);
    QCOMPARE(lastPhase, ForwardConfigPhase::Prepared);
    QVERIFY(session->sendActivate(prepare.context));
    QCOMPARE(QJsonDocument::fromJson(takeFrame(&client, &received)).object()
                 .value(QStringLiteral("messageType")),
             QJsonValue(QStringLiteral("ActivateConfig")));
    const QByteArray applied = fixture("config-result-applied");
    QVERIFY(!applied.isEmpty());
    client.write(frame(applied));
    QTRY_COMPARE_WITH_TIMEOUT(resultCount, 2, 5000);
    QCOMPARE(lastPhase, ForwardConfigPhase::Applied);

    QByteArray oversized(4, Qt::Uninitialized);
    qToBigEndian<quint32>(4097, reinterpret_cast<uchar *>(oversized.data()));
    client.write(oversized);
    QTRY_VERIFY_WITH_TIMEOUT(client.state() == QAbstractSocket::UnconnectedState, 5000);
    QVERIFY(!session);
}

void TestForwardTlsSession::rejectsWrongClaimAndUnknownCertificate()
{
    const auto clientCert = cert(m_directory.path(), QStringLiteral("client"));
    const QByteArray allowedFingerprint = QCryptographicHash::hash(
        clientCert.toDer(), QCryptographicHash::Sha256).toHex();
    QtTlsFrameServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost, 0,
        configuration(m_directory.path(), QStringLiteral("localhost"),
                      {clientCert, cert(m_directory.path(), QStringLiteral("unknown"))})));
    int admissions = 0;
    QObject::connect(&server, &QtTlsFrameServer::peerConnected, &server,
                     [&](auto *connection) {
        auto *session = new ForwardTlsSession(connection,
            [allowedFingerprint](QByteArrayView fingerprint)
                -> std::optional<TrustedForwardPeer> {
                if (fingerprint != allowedFingerprint) return std::nullopt;
                return trustedPeer();
            }, 8, &server);
        QObject::connect(session, &ForwardTlsSession::admitted,
                         &server, [&] { ++admissions; });
    });
    for (const auto &attempt : {qMakePair(QStringLiteral("client"), true),
                                 qMakePair(QStringLiteral("unknown"), false)}) {
        QSslSocket client;
        client.setSslConfiguration(configuration(m_directory.path(), attempt.first,
            {cert(m_directory.path(), QStringLiteral("localhost"))}));
        client.connectToHostEncrypted(QStringLiteral("127.0.0.1"), server.serverPort(),
                                      QStringLiteral("localhost"));
        QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(), 5000);
        client.write(frame(hello(attempt.second)));
        QTRY_VERIFY_WITH_TIMEOUT(
            client.state() == QAbstractSocket::UnconnectedState, 5000);
    }
    {
        QSslSocket client;
        auto noIdentity = QSslConfiguration::defaultConfiguration();
        noIdentity.setProtocol(QSsl::TlsV1_3OrLater);
        noIdentity.setCaCertificates(
            {cert(m_directory.path(), QStringLiteral("localhost"))});
        noIdentity.setPeerVerifyMode(QSslSocket::VerifyPeer);
        client.setSslConfiguration(noIdentity);
        client.connectToHostEncrypted(QStringLiteral("127.0.0.1"),
                                      server.serverPort(), QStringLiteral("localhost"));
        QTRY_VERIFY_WITH_TIMEOUT(
            client.state() == QAbstractSocket::UnconnectedState, 5000);
    }
    {
        QSslSocket client;
        client.setSslConfiguration(configuration(m_directory.path(),
            QStringLiteral("client"),
            {cert(m_directory.path(), QStringLiteral("localhost"))}));
        client.connectToHostEncrypted(QStringLiteral("127.0.0.1"),
                                      server.serverPort(), QStringLiteral("localhost"));
        QTRY_VERIFY_WITH_TIMEOUT(client.isEncrypted(), 5000);
        QByteArray oversized(4, Qt::Uninitialized);
        qToBigEndian<quint32>(16 * 1024 + 1,
                              reinterpret_cast<uchar *>(oversized.data()));
        client.write(oversized);
        QTRY_VERIFY_WITH_TIMEOUT(
            client.state() == QAbstractSocket::UnconnectedState, 5000);
    }
    QCOMPARE(admissions, 0);
}

QTEST_GUILESS_MAIN(TestForwardTlsSession)
#include "test_forward_tls_session.moc"
