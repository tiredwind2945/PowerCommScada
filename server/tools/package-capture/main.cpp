#include "powercommscada/persistence/mysql/MySqlPackageSnapshotRepository.h"
#include "powercommscada/project/EncryptedPackageCapture.h"
#include "powercommscada/project/ProductionPackageParticipants.h"
#include "powercommscada/project/PlainInstanceRecords.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/persistence/mysql/MySqlInstanceInstallation.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTextStream>
#include <QUuid>
#include <openssl/crypto.h>
#ifdef Q_OS_LINUX
#include <poll.h>
#include <unistd.h>
#endif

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
    parser.setApplicationDescription(QStringLiteral("Local instance snapshot capture, verification and independent candidate database installation. No deployment switch or activation."));
    parser.addHelpOption();
    parser.addPositionalArgument(QStringLiteral("operation"), QStringLiteral("export, verify, export-records, verify-records or install-independent"));
    parser.addOptions({
        {"output", "New absolute output path for export", "path"},
        {"input", "Existing capture for verify", "path"},
        {"storage-output", "New private relational image directory, in the same capture transaction", "path"},
        {"host-boundary", "Hold target table read locks while the stopped host snapshot is fixed over stdin"},
        {"connect-options", "Trusted target MySQL connection options", "options"},
        {"storage-input", "Verified extracted relational image directory for independent installation", "path"},
        {"installation-receipt", "New durable local receipt; reuse is rejected, inspect the original after interruption", "path"},
        {"review-password-env", "Optional target-generated password reference for a restricted review account", "name"},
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
    if (positional.size() != 1 || (positional[0] != u"export" && positional[0] != u"verify"
        && positional[0] != u"export-records" && positional[0] != u"verify-records" && positional[0] != u"install-independent"))
        return failure(u"OPERATION_INVALID");
    if(positional[0]==u"install-independent") {
        bool valid=false;const auto port=parser.value("port").toUInt(&valid);const auto env=parser.value("password-env").toUtf8();
        if(!valid||!port||port>65535||!qEnvironmentVariableIsSet(env.constData()))return failure(u"CAPTURE_DATABASE_CONFIG_INVALID");
        MySqlProbeConfig config;config.host=parser.value("host");config.port=quint16(port);
        if(parser.isSet("connect-options"))config.connectOptions=parser.value("connect-options");
        config.databaseName=parser.value("database");config.username=parser.value("username");
        QString reviewPassword;
        if(parser.isSet("review-password-env")) {
            const auto ref=parser.value("review-password-env").toUtf8();
            if(!qEnvironmentVariableIsSet(ref.constData()))return failure(u"INSTANCE_REVIEW_PASSWORD_REQUIRED");
            reviewPassword=QString::fromUtf8(qgetenv(ref.constData()));
            if(reviewPassword.isEmpty())return failure(u"INSTANCE_REVIEW_PASSWORD_REQUIRED");
        }
        const auto result=MySqlInstanceInstallation::install(config,QString::fromUtf8(qgetenv(env.constData())),parser.value("input"),parser.value("storage-input"),parser.value("installation-receipt"),reviewPassword);
        reviewPassword.fill(QChar{});reviewPassword.clear();
        if(!result)return failure(result.error().diagnosticCode);
        auto response=QJsonObject{{"schemaVersion",1},{"status","candidate_verified"},
            {"database",result.value().databaseName},{"sourceSchemaVersion",int(result.value().schemaVersion)},
            {"recordCount",QString::number(result.value().recordCount)},{"liveDataInstalled",false},{"activationEligible",false}};
        if(!result.value().reviewUsername.isEmpty())response.insert("reviewUsername",result.value().reviewUsername);
        QTextStream(stdout)<<QJsonDocument(response).toJson(QJsonDocument::Compact)<<'\n';
        return 0;
    }
    if(positional[0]==u"export-records"||positional[0]==u"verify-records") {
        const auto migrations=loadMySqlMigrations();
        if(!migrations||migrations.value().isEmpty())return failure(u"CAPTURE_MIGRATIONS_INVALID");
        const auto schema=quint32(migrations.value().last().logicalVersion);
        QString error;QJsonObject catalog;
        if(positional[0]==u"verify-records") {
            if(!verifyPlainInstanceRecords(parser.value("input"),schema,&catalog,&error))return failure(error);
        } else {
            bool validPort=false;const auto port=parser.value("port").toUInt(&validPort);
            const auto env=parser.value("password-env").toUtf8();
            if(!validPort||port<1||port>65535||!qEnvironmentVariableIsSet(env.constData())
                ||parser.value("source-deployment").isEmpty()||parser.value("source-identity-domain").isEmpty())
                return failure(u"CAPTURE_DATABASE_CONFIG_INVALID");
            MySqlProbeConfig config;config.host=parser.value("host");config.port=quint16(port);
            if(parser.isSet("connect-options"))config.connectOptions=parser.value("connect-options");
            config.databaseName=parser.value("database");config.username=parser.value("username");
            const auto repository=MySqlPackageSnapshotRepository::connect(config,QString::fromUtf8(qgetenv(env.constData())));
            if(!repository)return failure(repository.error().diagnosticCode);
            auto writer=PlainInstanceRecordsWriter::open(parser.value("output"),schema,&error);
            if(!writer)return failure(error);
            PackageSnapshotOptions options;options.storageDirectory=parser.value("storage-output");
            if(parser.isSet("host-boundary")) {
#ifdef Q_OS_LINUX
                options.fixStoppedHostFiles=[] {
                    QTextStream(stdout)<<"{\"schemaVersion\":1,\"status\":\"database_locked\"}\n"<<Qt::flush;
                    QDeadlineTimer deadline(120000);QByteArray input;
                    while(input.size()<64&&!deadline.hasExpired()) {
                        pollfd fd{STDIN_FILENO,POLLIN,0};
                        const auto ready=::poll(&fd,1,int(deadline.remainingTime()));
                        if(ready<0&&errno==EINTR)continue;
                        if(ready<=0)return false;
                        char data[64];const auto count=::read(STDIN_FILENO,data,sizeof(data));
                        if(count<=0)return false;input.append(data,int(count));
                        if(input.contains('\n'))return input=="host-fixed\n";
                    }
                    return false;
                };
#else
                return failure(u"PACKAGE_HOST_BOUNDARY_UNSUPPORTED");
#endif
            }
            const auto result=repository.value()->captureInstance([&](QStringView id,QByteArrayView bytes,QString *why){return writer->append(id,bytes,why);},options);
            if(!result)return failure(result.error().diagnosticCode);
            const auto &s=result.value();QJsonArray tables;
            for(const auto &t:s.tableCounts)tables.append(QJsonObject{{"name",t.tableName},{"count",QString::number(t.recordCount)},{"payloadIncluded",t.payloadIncluded}});
            PackageManifest m;m.formatVersion=2;m.scope=PackageScope::Instance;m.packageType=PackageCoverage::FullBackup;
            m.projects=s.projects;m.identitySnapshot=s.identitySnapshot;m.watermarks=s.watermarks;
            const auto encoded=QJsonDocument::fromJson(PackageManifestCodec::encode(m)).object();
            const QJsonObject snapshot{{"captureId",s.captureId},{"boundaryUtc",s.boundaryUtc.toUTC().toString(Qt::ISODateWithMs)},
                {"sourceDeploymentId",parser.value("source-deployment")},{"sourceIdentityDomainId",parser.value("source-identity-domain")},
                {"projects",encoded.value("projects")},{"identitySnapshot",encoded.value("identitySnapshot")},{"watermarks",encoded.value("watermarks")},
                {"tableCounts",tables},{"externalSecretRefs",QJsonArray::fromStringList(s.externalSecretRefs)}};
            if(!writer->finish(snapshot,&error))return failure(error);
            catalog={{"sourceSchemaVersion",int(schema)}};
        }
        QTextStream(stdout)<<QJsonDocument(QJsonObject{{"schemaVersion",1},{"status","verified"},{"coverage","database_snapshot"},
            {"sourceSchemaVersion",catalog.value("sourceSchemaVersion")},{"liveDataInstalled",false},{"activationEligible",false}}).toJson(QJsonDocument::Compact)<<'\n';
        return 0;
    }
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
    if(parser.isSet("connect-options"))config.connectOptions=parser.value("connect-options");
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
