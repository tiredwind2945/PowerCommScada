#include "powercommscada/persistence/mysql/MySqlPackageSnapshotRepository.h"
#include "powercommscada/project/EncryptedPackageCapture.h"
#include "powercommscada/project/ProductionPackageParticipants.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTextStream>
#include <QUuid>
#include <openssl/crypto.h>

using namespace powercommscada::project;
using namespace powercommscada::persistence::mysql;
namespace {
struct Key {
    QByteArray bytes;
    ~Key() { if (!bytes.isEmpty()) OPENSSL_cleanse(bytes.data(), bytes.size()); }
};
int failure(QStringView code) { QTextStream(stderr) << "Package capture failed: " << code << '\n'; return 2; }
void report(const PackageManifest &m, quint64 schemaVersion = 0) {
    quint64 records = 0, bytes = 0;
    QJsonArray entries;
    for (const auto &e : m.entries) {
        records += e.recordCount; bytes += e.uncompressedBytes;
        entries.append(QJsonObject{{"participantId", e.participantId},
            {"recordCount", QString::number(e.recordCount)}, {"bytes", QString::number(e.uncompressedBytes)}});
    }
    const QJsonObject result{{"schemaVersion", 1}, {"status", "verified"}, {"scope", packageScopeName(m.scope)},
        {"packageId", m.packageId}, {"sourceSchemaVersion", QString::number(schemaVersion)},
        {"projectCount", m.projects.size()}, {"accountCount", QString::number(m.identitySnapshot.accountCount)},
        {"roleCount", QString::number(m.identitySnapshot.roleCount)},
        {"recordCount", QString::number(records)}, {"bytes", QString::number(bytes)}, {"participants", entries}};
    QTextStream(stdout) << QJsonDocument(result).toJson(QJsonDocument::Compact) << '\n';
}
}
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Local read-only full-instance snapshot capture / authentication verification. No import or activation."));
    parser.addHelpOption();
    parser.addPositionalArgument(QStringLiteral("operation"), QStringLiteral("export or verify"));
    parser.addOptions({
        {"output", "New absolute output path for export", "path"},
        {"input", "Existing capture for verify", "path"},
        {"host", "MySQL host", "host", "127.0.0.1"},
        {"port", "MySQL TCP port", "port", "3306"},
        {"database", "MySQL database", "database"},
        {"username", "Dedicated read-only MySQL username", "username"},
        {"password-env", "Environment variable containing MySQL password (may be empty)", "name", "POWERCOMMSCADA_CAPTURE_DB_PASSWORD"},
        {"key-env", "Environment variable containing exactly 64 lowercase hex digits (256-bit key)", "name", "POWERCOMMSCADA_CAPTURE_KEY"},
        {"key-reference", "External versioned key reference; contains no key", "reference"},
        {"source-deployment", "Stable source deployment identifier", "id"},
        {"source-identity-domain", "Stable source identity domain identifier", "id"}
    });
    parser.process(app);
    const auto positional = parser.positionalArguments();
    if (positional.size() != 1 || (positional[0] != u"export" && positional[0] != u"verify"))
        return failure(u"OPERATION_INVALID");
    const auto keyEnvironment = parser.value(QStringLiteral("key-env")).toUtf8();
    auto keyHex = qgetenv(keyEnvironment.constData());
    Key key{QByteArray::fromHex(keyHex)};
    const bool validKey = keyHex.size() == 64 && key.bytes.size() == 32 && key.bytes.toHex() == keyHex;
    if (!keyHex.isEmpty()) OPENSSL_cleanse(keyHex.data(), keyHex.size());
    if (!validKey) return failure(u"CAPTURE_KEY_INVALID");
    PackageParticipantRegistry registry; QString error;
    if (!registerProductionPackageParticipants(&registry, &error)) return failure(u"CAPTURE_REGISTRY_INVALID");
    if (positional[0] == u"verify") {
        PackageManifest manifest;
        if (!EncryptedPackageCaptureVerifier::verify(parser.value(QStringLiteral("input")), key.bytes,
            registry, &manifest, {}, &error)) return failure(error);
        if (manifest.scope == PackageScope::Instance
            && manifest.sourceSchemaVersion != 30 && manifest.sourceSchemaVersion != 31
            && manifest.sourceSchemaVersion != 32 && manifest.sourceSchemaVersion != 33
            && manifest.sourceSchemaVersion != 34 && manifest.sourceSchemaVersion != 35
            && manifest.sourceSchemaVersion != 36 && manifest.sourceSchemaVersion != 37
            && manifest.sourceSchemaVersion != 38 && manifest.sourceSchemaVersion != 39 && manifest.sourceSchemaVersion != 40 && manifest.sourceSchemaVersion != 41 && manifest.sourceSchemaVersion != 42 && manifest.sourceSchemaVersion != 43 && manifest.sourceSchemaVersion != 44 && manifest.sourceSchemaVersion != 45 && manifest.sourceSchemaVersion != 46 && manifest.sourceSchemaVersion != 47 && manifest.sourceSchemaVersion != 48 && manifest.sourceSchemaVersion != 49 && manifest.sourceSchemaVersion != 50 && manifest.sourceSchemaVersion != 51 && manifest.sourceSchemaVersion != 52 && manifest.sourceSchemaVersion != 53 && manifest.sourceSchemaVersion != 54)
            return failure(u"CAPTURE_SOURCE_SCHEMA_UNSUPPORTED");
        report(manifest, manifest.sourceSchemaVersion); return 0;
    }
    bool ok = false; const int port = parser.value(QStringLiteral("port")).toInt(&ok);
    const auto passwordEnvironment = parser.value(QStringLiteral("password-env")).toUtf8();
    if (!ok || port < 1 || port > 65535 || !qEnvironmentVariableIsSet(passwordEnvironment.constData()))
        return failure(u"CAPTURE_DATABASE_CONFIG_INVALID");
    MySqlProbeConfig config;
    config.host = parser.value(QStringLiteral("host")); config.port = static_cast<quint16>(port);
    config.databaseName = parser.value(QStringLiteral("database")); config.username = parser.value(QStringLiteral("username"));
    const auto repository = MySqlPackageSnapshotRepository::connect(config,
        QString::fromUtf8(qgetenv(passwordEnvironment.constData())));
    if (!repository) return failure(repository.error().diagnosticCode);
    auto writer = EncryptedPackageCaptureWriter::open(parser.value(QStringLiteral("output")), key.bytes, registry, {}, &error);
    if (!writer) return failure(error);
    const auto snapshot = repository.value()->captureInstance([&](QStringView id, QByteArrayView data, QString *why) {
        return writer->append(id, data, why);
    });
    if (!snapshot) return failure(snapshot.error().diagnosticCode);
    PackageManifest m;
    m.formatVersion = PackageManifest::CurrentFormatVersion; m.scope = PackageScope::Instance;
    m.packageType = PackageCoverage::FullBackup;
    m.packageId = snapshot.value().captureId;
    m.producerVersion = QStringLiteral("PowerCommSCADA-capture-v2");
    m.sourceDeploymentId = parser.value(QStringLiteral("source-deployment"));
    m.sourceIdentityDomainId = parser.value(QStringLiteral("source-identity-domain"));
    m.exportBoundaryUtc = snapshot.value().boundaryUtc;
    m.security = {true, QStringLiteral("AES-256-GCM"), parser.value(QStringLiteral("key-reference"))};
    for (const auto &p : productionPackageParticipantDescriptors())
        if (p.coverage.contains(PackageCoverage::FullBackup)) m.modules.push_back({p.participantId, productionPackageParticipantSchemaVersion(p,snapshot.value().sourceSchemaVersion), true});
    m.projects = snapshot.value().projects; m.identitySnapshot = snapshot.value().identitySnapshot;
    m.watermarks = snapshot.value().watermarks; m.entries = writer->entries();
    // Empty tables still have explicit participant boundaries and digests.
    for (const auto &entry : m.entries) {
        bool declared = false;
        for (const auto &watermark : m.watermarks)
            if (watermark.participantId == entry.participantId) { declared = true; break; }
        if (!declared) {
            PackageWatermarkSummary watermark;
            watermark.participantId = entry.participantId;
            watermark.recordCount = entry.recordCount;
            watermark.contentSha256 = entry.sha256;
            m.watermarks.append(watermark);
        }
    }
    m.sourceSchemaVersion = snapshot.value().sourceSchemaVersion;
    m.externalSecretRefs = snapshot.value().externalSecretRefs;
    if (!writer->finish(m, &error)) return failure(error);
    writer.reset();
    PackageManifest verified;
    if (!EncryptedPackageCaptureVerifier::verify(parser.value(QStringLiteral("output")), key.bytes,
        registry, &verified, {}, &error)) return failure(error);
    report(verified, snapshot.value().sourceSchemaVersion); return 0;
}
