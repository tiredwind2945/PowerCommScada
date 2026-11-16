#include "powercommscada/project/EncryptedPackageCapture.h"
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

using namespace powercommscada::project;
namespace {
PackageParticipantRegistry registry() {
    PackageParticipantRegistry r;
    r.add({QStringLiteral("project.metadata"), QStringLiteral("project"), 1, {},
           {PackageCoverage::FullProject, PackageCoverage::FullBackup}});
    r.add({QStringLiteral("identity.accounts"), QStringLiteral("identity"), 1, {},
           {PackageCoverage::FullProject, PackageCoverage::FullBackup}});
    return r;
}
PackageManifest manifest(const QVector<PackageEntry> &entries) {
    PackageManifest m;
    m.packageId = QStringLiteral("capture-test"); m.packageType = PackageCoverage::FullBackup;
    m.producerVersion = QStringLiteral("test"); m.sourceDeploymentId = QStringLiteral("source");
    m.sourceIdentityDomainId = QStringLiteral("identity"); m.projectId = QStringLiteral("p");
    m.projectRevisionId = QStringLiteral("r"); m.authzVersion = QStringLiteral("1");
    m.exportBoundaryUtc = QDateTime::currentDateTimeUtc();
    m.security = {true, QStringLiteral("AES-256-GCM"), QStringLiteral("env:test-key")};
    m.modules = {{QStringLiteral("project.metadata"), 1, true},
                 {QStringLiteral("identity.accounts"), 1, true}};
    m.entries = entries;
    return m;
}
const QByteArray Key(32, '\x19');
const QByteArray Record(R"({"schemaVersion":1,"test":"sensitive-identity-hash"})");
bool create(const QString &path, QString *error) {
    auto w = EncryptedPackageCaptureWriter::open(path, Key, registry(), {}, error);
    return w && w->append(QStringLiteral("identity.accounts"), Record, error)
        && w->finish(manifest(w->entries()), error);
}
}
class TestEncryptedPackageCapture : public QObject {
    Q_OBJECT
private slots:
    void encryptedRoundTripWithZeroParticipant();
    void wrongKeyTamperingTruncationAndTrailingBytesReject();
    void cancellationAndBadManifestLeaveNoFile();
    void boundedRecordAndTotalQuotas();
    void neverReplacesDestinationEvenIfCreatedDuringCapture();
    void freshNonceForEveryCapture();
    void largeRecordExceedsFormerLimit();
};
void TestEncryptedPackageCapture::encryptedRoundTripWithZeroParticipant() {
    QTemporaryDir dir;
    const auto path = dir.filePath(QStringLiteral("capture.pcspkg")); QString error;
    QVERIFY2(create(path, &error), qPrintable(error));
    QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly)); const auto data = file.readAll();
    QVERIFY(data.startsWith("PCSPKG2\n")); QVERIFY(!data.contains("sensitive-identity-hash"));
    QVERIFY(!data.contains("identity.accounts")); QVERIFY(!data.contains("capture-test"));
    QVERIFY(!(file.permissions() & (QFile::ReadGroup | QFile::WriteGroup | QFile::ReadOther | QFile::WriteOther)));
    PackageManifest decoded;
    QVERIFY2(EncryptedPackageCaptureVerifier::verify(path, Key, registry(), &decoded, {}, &error), qPrintable(error));
    QCOMPARE(decoded.packageId, QStringLiteral("capture-test")); QCOMPARE(decoded.entries.size(), 2);
    QCOMPARE(decoded.entries[0].recordCount + decoded.entries[1].recordCount, quint64{1});
    QCOMPARE(QDir(dir.path()).entryList(QDir::Files | QDir::Hidden).size(), 1);
}
void TestEncryptedPackageCapture::wrongKeyTamperingTruncationAndTrailingBytesReject() {
    QTemporaryDir dir; QString error;
    const auto original = dir.filePath(QStringLiteral("original")); QVERIFY(create(original, &error));
    QFile f(original); QVERIFY(f.open(QIODevice::ReadOnly)); const auto bytes = f.readAll();
    PackageManifest m; m.packageId = QStringLiteral("untrusted");
    QVERIFY(!EncryptedPackageCaptureVerifier::verify(original, QByteArray(32, '\x20'), registry(), &m, {}, &error));
    QVERIFY(m.packageId.isEmpty());
    QVector<QByteArray> corruptions;
    for (const int offset : {0, 9, 23, static_cast<int>(bytes.size() - 1)}) {
        auto copy = bytes; copy[offset] = static_cast<char>(copy[offset] ^ 0x40); corruptions.push_back(copy);
    }
    corruptions.push_back(bytes.first(bytes.size() - 1));
    corruptions.push_back(bytes.first(35)); corruptions.push_back(bytes + QByteArray("tail"));
    for (qsizetype i = 0; i < corruptions.size(); ++i) {
        const auto bad = dir.filePath(QStringLiteral("bad-%1").arg(i)); QFile out(bad);
        QVERIFY(out.open(QIODevice::WriteOnly)); QCOMPARE(out.write(corruptions[i]), corruptions[i].size()); out.close();
        m.packageId = QStringLiteral("untrusted");
        QVERIFY(!EncryptedPackageCaptureVerifier::verify(bad, Key, registry(), &m, {}, &error));
        QVERIFY(m.packageId.isEmpty());
    }
}
void TestEncryptedPackageCapture::cancellationAndBadManifestLeaveNoFile() {
    QTemporaryDir dir; const auto path = dir.filePath(QStringLiteral("capture")); QString error;
    { auto w = EncryptedPackageCaptureWriter::open(path, Key, registry(), {}, &error); QVERIFY(w);
      QVERIFY(w->append(QStringLiteral("identity.accounts"), Record)); }
    QVERIFY(!QFileInfo::exists(path)); QVERIFY(QDir(dir.path()).entryList(QDir::Files | QDir::Hidden).isEmpty());
    { auto w = EncryptedPackageCaptureWriter::open(path, Key, registry(), {}, &error); QVERIFY(w);
      QVERIFY(w->append(QStringLiteral("identity.accounts"), Record)); auto m = manifest(w->entries());
      m.entries[0].recordCount = 2; QVERIFY(!w->finish(m, &error));
      QVERIFY(!w->append(QStringLiteral("identity.accounts"), Record)); }
    QVERIFY(!QFileInfo::exists(path)); QVERIFY(QDir(dir.path()).entryList(QDir::Files | QDir::Hidden).isEmpty());
}
void TestEncryptedPackageCapture::boundedRecordAndTotalQuotas() {
    QTemporaryDir dir; const auto path = dir.filePath(QStringLiteral("capture")); QString error;
    PackageCaptureLimits limits; limits.maximumRecordBytes = 4;
    { auto w = EncryptedPackageCaptureWriter::open(path, Key, registry(), limits, &error); QVERIFY(w);
      QVERIFY(!w->append(QStringLiteral("identity.accounts"), Record, &error));
      QCOMPARE(error, QStringLiteral("CAPTURE_RECORD_LIMIT")); }
    limits.maximumRecordBytes = 1024; limits.package.maximumTotalRecords = 1;
    { auto w = EncryptedPackageCaptureWriter::open(path, Key, registry(), limits, &error); QVERIFY(w);
      QVERIFY(w->append(QStringLiteral("identity.accounts"), Record, &error));
      QVERIFY(!w->append(QStringLiteral("identity.accounts"), Record, &error)); }
    QVERIFY(!QFileInfo::exists(path));
    { auto w = EncryptedPackageCaptureWriter::open(path, Key, registry(), {}, &error); QVERIFY(w);
      QVERIFY(!w->append(QStringLiteral("unknown"), Record, &error)); }
    QVERIFY(create(path, &error)); PackageManifest m;
    limits.package.maximumTotalRecords = 0;
    QVERIFY(!EncryptedPackageCaptureVerifier::verify(path, Key, registry(), &m, limits, &error));
    limits.package.maximumTotalRecords = 1;
    limits.maximumRecordBytes = 4;
    QVERIFY(!EncryptedPackageCaptureVerifier::verify(path, Key, registry(), &m, limits, &error));
}
void TestEncryptedPackageCapture::neverReplacesDestinationEvenIfCreatedDuringCapture() {
    QTemporaryDir dir; const auto path = dir.filePath(QStringLiteral("capture")); QString error;
    auto w = EncryptedPackageCaptureWriter::open(path, Key, registry(), {}, &error); QVERIFY(w);
    QVERIFY(w->append(QStringLiteral("identity.accounts"), Record, &error));
    QFile f(path); QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::NewOnly)); QCOMPARE(f.write("keep"), qint64{4}); f.close();
    QVERIFY(!w->finish(manifest(w->entries()), &error));
    QVERIFY(f.open(QIODevice::ReadOnly)); QCOMPARE(f.readAll(), QByteArray("keep"));
    QVERIFY(!EncryptedPackageCaptureWriter::open(path, Key, registry(), {}, &error));
}
void TestEncryptedPackageCapture::largeRecordExceedsFormerLimit() {
    if(!qEnvironmentVariableIsSet("POWERCOMMSCADA_TEST_LARGE_PACKAGE_RECORD"))QSKIP("Explicit large record test only");
    QTemporaryDir dir;QVERIFY(dir.isValid());QString error;
    QByteArray record("{\"data\":\"");record.append(QByteArray(193*1024*1024,'x'));record.append("\"}");
    const auto path=dir.filePath("large-record.pcspkg");
    auto writer=EncryptedPackageCaptureWriter::open(path,Key,registry(),{},&error);QVERIFY2(writer,qPrintable(error));
    QVERIFY2(writer->append(QStringLiteral("project.metadata"),record,&error),qPrintable(error));
    QVERIFY2(writer->finish(manifest(writer->entries()),&error),qPrintable(error));writer.reset();
    PackageManifest decoded;QVERIFY2(EncryptedPackageCaptureVerifier::verify(path,Key,registry(),&decoded,{},&error),qPrintable(error));
    QCOMPARE(decoded.entries.size(),2);QCOMPARE(decoded.entries[0].recordCount+decoded.entries[1].recordCount,quint64(1));
}
void TestEncryptedPackageCapture::freshNonceForEveryCapture() {
    QTemporaryDir dir; QString error;
    const auto first = dir.filePath(QStringLiteral("one")), second = dir.filePath(QStringLiteral("two"));
    QVERIFY(create(first, &error)); QVERIFY(create(second, &error));
    QFile a(first), b(second); QVERIFY(a.open(QIODevice::ReadOnly)); QVERIFY(b.open(QIODevice::ReadOnly));
    QVERIFY(a.read(20).mid(8) != b.read(20).mid(8));
}
QTEST_GUILESS_MAIN(TestEncryptedPackageCapture)
#include "test_encrypted_package_capture.moc"
