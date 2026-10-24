#include "powercommscada/project/PackageOperationAuthorization.h"
#include "powercommscada/identity/IIdentityRepository.h"
#include "powercommscada/identity/ISessionRepository.h"
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QTest>
#include <limits>
#include <stdexcept>
#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

using namespace powercommscada;
using namespace project;
using persistence::DbErrorCode;
using persistence::DbResult;
namespace {
const auto Now = QDateTime::fromString(QStringLiteral("2026-10-13T02:00:00.000Z"), Qt::ISODateWithMs);
const PackageOperationActor Actor{QStringLiteral("human-1"), QStringLiteral("session-1"), 17};
InstanceGrant grant(InstancePackageOperation operation = InstancePackageOperation::BackupRestore) {
    return {QStringLiteral("grant-1"), QStringLiteral("instance-1"), Actor.subjectId,
        PackageOperationAuthorization::requiredPermissions(operation), Actor.authzVersion,
        Now.addSecs(-60), Now.addSecs(600), true};
}
CurrentPackageSubject subject() {
    CurrentPackageSubject value;
    value.actor = Actor; value.kind = PackageSubjectKind::HumanUser;
    value.enabled = true; value.sessionValid = true;
    value.passwordChangeRequired = false; value.sensitiveActionsAllowed = true;
    value.sessionExpiresAtUtc = Now.addSecs(1200);
    return value;
}
PackageOperationAuthorizationRequest request(InstancePackageOperation operation = InstancePackageOperation::BackupRestore) {
    return {QStringLiteral("instance-1"), Actor, operation, PackageAuthorizationStage::Validate, Actor.subjectId};
}
template<class T> DbResult<T> unavailable() {
    return DbResult<T>::failure({DbErrorCode::Unavailable, QStringLiteral("不可用"), QStringLiteral("TEST_UNAVAILABLE"), false});
}
class Provider final : public IInstancePackageAuthorizationProvider {
public:
    CurrentInstancePackageAuthorization state{QStringLiteral("instance-1"), subject(), {grant()}};
    int calls = 0;
    bool failed = false, throws = false;
    std::function<void()> duringRead;
    DbResult<CurrentInstancePackageAuthorization> readCurrent(QStringView, const PackageOperationActor &) override {
        ++calls;
        if (duringRead) duringRead();
        if (throws) throw std::runtime_error("test provider");
        return failed ? unavailable<CurrentInstancePackageAuthorization>() : DbResult<CurrentInstancePackageAuthorization>::success(state);
    }
};
class Identities final : public identity::IIdentityRepository {
public:
    identity::LoginIdentityRecord record;
    int reads = 0;
    bool missing = false, failed = false;
    DbResult<identity::LoginIdentityRecord> create(const identity::LoginIdentityRecord &) override { return unavailable<identity::LoginIdentityRecord>(); }
    DbResult<std::optional<identity::LoginIdentityRecord>> findForLogin(QStringView) override { return unavailable<std::optional<identity::LoginIdentityRecord>>(); }
    DbResult<std::optional<identity::LoginIdentityRecord>> findById(QStringView id) override {
        ++reads;
        if (failed) return unavailable<std::optional<identity::LoginIdentityRecord>>();
        return DbResult<std::optional<identity::LoginIdentityRecord>>::success(
            missing || id != record.user.userId ? std::nullopt : std::optional(record));
    }
};
class Sessions final : public identity::ISessionRepository {
public:
    identity::SessionRecord record;
    int reads = 0;
    bool missing = false;
    DbResult<identity::SessionRecord> create(const identity::SessionRecord &) override { return unavailable<identity::SessionRecord>(); }
    DbResult<std::optional<identity::SessionRecord>> findByTokenHash(QByteArrayView) override { return unavailable<std::optional<identity::SessionRecord>>(); }
    DbResult<std::optional<identity::SessionRecord>> findById(QStringView id) override {
        ++reads;
        return DbResult<std::optional<identity::SessionRecord>>::success(
            missing || id != record.sessionId ? std::nullopt : std::optional(record));
    }
    DbResult<identity::SessionRecord> recordActivity(QStringView, quint64, const QDateTime &, const QDateTime &) override { return unavailable<identity::SessionRecord>(); }
    DbResult<identity::SessionRecord> revokeByTokenHash(QByteArrayView, const QDateTime &, QStringView) override { return unavailable<identity::SessionRecord>(); }
    DbResult<quint64> revokeAllForUser(QStringView, const QDateTime &, QStringView) override { return unavailable<quint64>(); }
};
bool privateFile(const QString &path, const QByteArray &bytes) {
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly)
        && file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner)
        && file.write(bytes) == bytes.size() && file.commit();
}
QJsonObject configurationObject() {
    return QJsonDocument::fromJson(InstanceGrantConfigurationCodec::encode({1, QStringLiteral("instance-1"), {grant()}})).object();
}
}

class TestPackageOperationAuthorization : public QObject {
    Q_OBJECT
private slots:
    void requiresOneGrantForEveryPermissionAndInstance();
    void currentHumanSensitiveSessionCannotBeOverridden();
    void eachStageRereadsCurrentGrantsAndOwnershipOnlyRestricts();
    void cancellationAndProviderFailureNeverPermit();
    void boundariesUseTimeAfterProviderAndCurrentVersion();
    void strictConfigurationRejectsClientFieldsAndUnboundedInput();
    void deploymentProviderRechecksSubjectAfterConfigurationRead();
    void repositorySessionReaderHonorsRealSessionEvaluation();
    void protectedFileReloadsRevocationAndRejectsUnsafeFiles();
};

void TestPackageOperationAuthorization::requiresOneGrantForEveryPermissionAndInstance() {
    Provider provider;
    PackageOperationAuthorization service(provider, [] { return Now; });
    QVERIFY(service.authorize(request()));
    const auto all = grant().permissions;
    for (const auto &permission : all) {
        provider.state.grants = {grant()};
        provider.state.grants[0].permissions.remove(permission);
        auto other = grant(); other.grantId = QStringLiteral("grant-2"); other.permissions = {permission};
        provider.state.grants.append(other);
        QVERIFY(!service.authorize(request())); // No action union across grants.
    }
    provider.state.grants = {grant()};
    provider.state.grants[0].instanceId = QStringLiteral("other-instance");
    QVERIFY(!service.authorize(request()));
    provider.state.grants = {grant()};
    provider.state.grants[0].subjectId = QStringLiteral("other-human");
    QVERIFY(!service.authorize(request()));
    provider.state.grants = {grant()};
    QVERIFY(!service.authorize(request(InstancePackageOperation::BackupExport)));
    provider.state.grants = {grant(InstancePackageOperation::BackupExport)};
    QVERIFY(service.authorize(request(InstancePackageOperation::BackupExport)));
    QVERIFY(!service.authorize(request()));
    provider.state.grants[0].permissions.unite(grant().permissions);
    QVERIFY(service.authorize(request()));
    QVERIFY(service.authorize(request(InstancePackageOperation::BackupExport)));
}

void TestPackageOperationAuthorization::currentHumanSensitiveSessionCannotBeOverridden() {
    Provider provider;
    PackageOperationAuthorization service(provider, [] { return Now; });
    for (auto kind : {PackageSubjectKind::Unknown, PackageSubjectKind::SystemSubject, PackageSubjectKind::ForwardNode}) {
        provider.state.subject = subject(); provider.state.subject.kind = kind;
        QVERIFY(!service.authorize(request())); // Same subject string and full grant cannot impersonate a human.
    }
    for (int change = 0; change != 7; ++change) {
        provider.state.subject = subject();
        switch (change) {
        case 0: provider.state.subject.enabled = false; break;
        case 1: provider.state.subject.sessionValid = false; break;
        case 2: provider.state.subject.passwordChangeRequired = true; break;
        case 3: provider.state.subject.sensitiveActionsAllowed = false; break;
        case 4: provider.state.subject.actor.sessionId = QStringLiteral("different-session"); break;
        case 5: provider.state.subject.actor.subjectId = QStringLiteral("different-human"); break;
        case 6: provider.state.subject.sessionExpiresAtUtc = Now; break;
        }
        QVERIFY(!service.authorize(request()));
    }
    provider.state.subject = {}; // Secure defaults, even with complete deployment grant.
    QVERIFY(!service.authorize(request()));
}

void TestPackageOperationAuthorization::eachStageRereadsCurrentGrantsAndOwnershipOnlyRestricts() {
    Provider provider;
    PackageOperationAuthorization service(provider, [] { return Now; });
    for (auto operation : {InstancePackageOperation::BackupExport, InstancePackageOperation::BackupRestore}) {
        for (auto stage : {PackageAuthorizationStage::Create, PackageAuthorizationStage::Validate, PackageAuthorizationStage::Capture,
                PackageAuthorizationStage::Commit, PackageAuthorizationStage::Query, PackageAuthorizationStage::Download}) {
            provider.state.grants = {grant(operation)};
            auto context = request(operation); context.stage = stage;
            const int before = provider.calls;
            const auto receipt = service.authorize(context);
            QVERIFY(receipt); QCOMPARE(provider.calls, before + 1);
            QCOMPARE(receipt.value().stage, stage);
            provider.state.grants.clear();
            QVERIFY(!service.authorize(context)); QCOMPARE(provider.calls, before + 2);
            // A previous receipt and task ownership confer no reusable permit.
        }
    }
    provider.state.grants = {grant()};
    auto context = request(); context.taskOwnerSubjectId = QStringLiteral("someone-else");
    const int before = provider.calls;
    QVERIFY(!service.authorize(context)); QCOMPARE(provider.calls, before);
    context.taskOwnerSubjectId.clear();
    QVERIFY(service.authorize(context));
    provider.state.grants.clear();
    context.taskOwnerSubjectId = Actor.subjectId;
    QVERIFY(!service.authorize(context));
}

void TestPackageOperationAuthorization::cancellationAndProviderFailureNeverPermit() {
    Provider provider;
    PackageOperationAuthorization service(provider, [] { return Now; });
    PackageCancellationToken alreadyCancelled; alreadyCancelled.cancel();
    const auto before = service.authorize(request(), &alreadyCancelled);
    QVERIFY(!before); QCOMPARE(before.error().code, DbErrorCode::Conflict); QCOMPARE(provider.calls, 0);
    PackageCancellationToken duringRead;
    provider.duringRead = [&] { duringRead.cancel(); };
    QVERIFY(!service.authorize(request(), &duringRead)); QCOMPARE(provider.calls, 1);
    provider.duringRead = {}; provider.failed = true;
    QVERIFY(!service.authorize(request()));
    provider.failed = false; provider.throws = true;
    QVERIFY(!service.authorize(request()));
    provider.throws = false;
    PackageOperationAuthorization brokenClock(provider, []()->QDateTime { throw std::runtime_error("clock"); });
    QVERIFY(!brokenClock.authorize(request()));
    DeploymentInstanceGrantProvider empty(QStringLiteral("instance-1"), {}, {});
    PackageOperationAuthorization unavailableService(empty, [] { return Now; });
    QVERIFY(!unavailableService.authorize(request()));
}

void TestPackageOperationAuthorization::boundariesUseTimeAfterProviderAndCurrentVersion() {
    Provider provider; auto now = Now;
    PackageOperationAuthorization service(provider, [&] { return now; });
    provider.state.grants[0].validFromUtc = Now;
    QVERIFY(service.authorize(request()));
    provider.state.grants[0].validUntilUtc = Now.addMSecs(1);
    provider.duringRead = [&] { now = Now.addMSecs(1); };
    QVERIFY(!service.authorize(request())); // Inclusive start, exclusive end; no pre-read time cache.
    provider.duringRead = {}; now = Now; provider.state.grants = {grant()};
    ++provider.state.subject.actor.authzVersion;
    QVERIFY(!service.authorize(request()));
    provider.state.subject = subject(); ++provider.state.grants[0].authzVersion;
    QVERIFY(!service.authorize(request()));
    provider.state.grants = {grant(), grant()}; // Ambiguous duplicated grant IDs fail closed.
    QVERIFY(!service.authorize(request()));
    provider.state.grants = {grant()}; provider.state.grants[0].enabled = false;
    QVERIFY(!service.authorize(request()));
    auto context = request(); context.operation = InstancePackageOperation::Unknown;
    QVERIFY(!service.authorize(context));
    context = request(); context.stage = static_cast<PackageAuthorizationStage>(99);
    QVERIFY(!service.authorize(context));
}

void TestPackageOperationAuthorization::strictConfigurationRejectsClientFieldsAndUnboundedInput() {
    const auto original = InstanceGrantConfigurationCodec::encode({1, QStringLiteral("instance-1"), {grant()}});
    InstanceGrantConfiguration decoded; QString error;
    QVERIFY(InstanceGrantConfigurationCodec::decode(original, &decoded, &error));
    QCOMPARE(InstanceGrantConfigurationCodec::encode(decoded), original);
    const auto reject = [&](QJsonObject object) { return !InstanceGrantConfigurationCodec::decode(QJsonDocument(object).toJson(), &decoded, &error); };
    auto object = configurationObject(); object["approved"] = true; QVERIFY(reject(object));
    object = configurationObject(); object["schemaVersion"] = 2; QVERIFY(reject(object));
    for (int change = 0; change != 8; ++change) {
        object = configurationObject(); auto values = object["grants"].toArray(); auto value = values[0].toObject();
        switch (change) {
        case 0: value["projectId"] = QStringLiteral("project-1"); break;
        case 1: value["authzVersion"] = QStringLiteral("18446744073709551616"); break;
        case 2: value["authzVersion"] = 17; break;
        case 3: value["authzVersion"] = QStringLiteral("017"); break;
        case 4: value["permissions"] = QJsonArray{QStringLiteral("backup.full.restore"), QStringLiteral("backup.full.restore")}; break;
        case 5: value["validFrom"] = QStringLiteral("2026-10-13T02:00:00+00:00"); break;
        case 6: value["subjectId"] = QStringLiteral("human-1\n"); break;
        case 7: value["permissions"] = QJsonArray{QStringLiteral("admin")}; break;
        }
        values[0] = value; object["grants"] = values; QVERIFY(reject(object));
    }
    object = configurationObject(); auto values = object["grants"].toArray(); values.append(values[0]); object["grants"] = values; QVERIFY(reject(object));
    QVERIFY(!InstanceGrantConfigurationCodec::decode(QByteArray(InstanceGrantConfigurationCodec::MaximumBytes + 1, ' '), &decoded));
    InstanceGrantConfiguration oversized{1, QStringLiteral("instance-1"), {}};
    for (qsizetype i = 0; i <= InstanceGrantConfigurationCodec::MaximumGrants; ++i) {
        auto value = grant(); value.grantId = QStringLiteral("grant-%1").arg(i); oversized.grants.append(value);
    }
    QVERIFY(InstanceGrantConfigurationCodec::encode(oversized).isEmpty());
    auto maximum = grant(); maximum.authzVersion = std::numeric_limits<quint64>::max();
    QVERIFY(InstanceGrantConfigurationCodec::decode(InstanceGrantConfigurationCodec::encode({1, QStringLiteral("instance-1"), {maximum}}), &decoded));
    QCOMPARE(decoded.grants[0].authzVersion, maximum.authzVersion);
}

void TestPackageOperationAuthorization::deploymentProviderRechecksSubjectAfterConfigurationRead() {
    auto current = subject(); int reads = 0; bool forceRestriction = false;
    DeploymentInstanceGrantProvider provider(QStringLiteral("instance-1"), [&](const PackageOperationActor &) {
        ++reads; return DbResult<CurrentPackageSubject>::success(current);
    }, [&] {
        if (forceRestriction) current.passwordChangeRequired = true;
        return DbResult<QByteArray>::success(InstanceGrantConfigurationCodec::encode({1, QStringLiteral("instance-1"), {grant()}}));
    });
    PackageOperationAuthorization service(provider, [] { return Now; });
    QVERIFY(service.authorize(request())); QCOMPARE(reads, 2);
    forceRestriction = true;
    QVERIFY(!service.authorize(request())); QCOMPARE(reads, 4);
    current = subject(); current.kind = PackageSubjectKind::ForwardNode;
    QVERIFY(!service.authorize(request())); QCOMPARE(reads, 5);
}

void TestPackageOperationAuthorization::repositorySessionReaderHonorsRealSessionEvaluation() {
    Identities identities; Sessions sessions;
    auto &user = identities.record.user;
    user.userId = Actor.subjectId; user.username = user.normalizedUsername = QStringLiteral("user1");
    user.displayName = QStringLiteral("User"); user.authzVersion = Actor.authzVersion;
    identities.record.password={identity::PasswordHasher::algorithmId(),identity::PasswordHasher::formatVersion(),600000,
        QByteArray(16,'s'),QByteArray(32,'h'),"fixture.pepper"};
    user.createdAtUtc = user.updatedAtUtc = Now.addSecs(-600);
    const auto issued = identity::SessionTokenService{}.issue(user, Now.addSecs(-60));
    QVERIFY(issued); sessions.record = issued->record;
    auto actor = Actor; actor.sessionId = sessions.record.sessionId;
    auto reader = DeploymentInstanceGrantProvider::humanSessionReader(identities, sessions, [] { return Now; });
    const auto loaded = reader(actor); QVERIFY(loaded);
    QCOMPARE(loaded.value().kind, PackageSubjectKind::HumanUser);
    QVERIFY(loaded.value().sensitiveActionsAllowed);
    const auto password=identities.record.password;identities.record.password.derivedKey.clear();QVERIFY(!reader(actor));
    identities.record.password=password;
    user.passwordChangeRequired = true;
    const auto restricted = reader(actor); QVERIFY(restricted);
    QVERIFY(!restricted.value().sensitiveActionsAllowed); QVERIFY(restricted.value().passwordChangeRequired);
    user.passwordChangeRequired = false; sessions.record.revokedAtUtc = Now; sessions.record.revokeReason = QStringLiteral("logout");
    QVERIFY(!reader(actor));
    sessions.record = issued->record; ++user.authzVersion;
    QVERIFY(!reader(actor));
    user.authzVersion = Actor.authzVersion; sessions.record.idleExpiresAtUtc = Now;
    QVERIFY(!reader(actor));
    sessions.record = issued->record; user.enabled = false;
    QVERIFY(!reader(actor));
    user.enabled = true; identities.failed = true;
    QVERIFY(!reader(actor));
}

void TestPackageOperationAuthorization::protectedFileReloadsRevocationAndRejectsUnsafeFiles() {
#ifndef Q_OS_UNIX
    const auto reader = DeploymentInstanceGrantProvider::protectedFileReader(QStringLiteral("C:/protected/grants.json"));
    QVERIFY(!reader());
#else
    QTemporaryDir directory; QVERIFY(directory.isValid());
    QVERIFY(QFile::setPermissions(directory.path(), QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
    const auto path = QDir(directory.path()).filePath(QStringLiteral("instance-grants.json"));
    auto configuration = InstanceGrantConfiguration{1, QStringLiteral("instance-1"), {grant()}};
    QVERIFY(privateFile(path, InstanceGrantConfigurationCodec::encode(configuration)));
    auto current = subject();
    DeploymentInstanceGrantProvider provider(QStringLiteral("instance-1"), [&](const PackageOperationActor &) {
        return DbResult<CurrentPackageSubject>::success(current);
    }, DeploymentInstanceGrantProvider::protectedFileReader(path));
    PackageOperationAuthorization service(provider, [] { return Now; });
    auto context = request(); context.stage = PackageAuthorizationStage::Query;
    QVERIFY(service.authorize(context));
    configuration.grants[0].enabled = false;
    QVERIFY(privateFile(path, InstanceGrantConfigurationCodec::encode(configuration)));
    context.stage = PackageAuthorizationStage::Download;
    QVERIFY(!service.authorize(context)); // Same provider, actual atomic disk update, no cache.
    configuration.grants[0].enabled = true;
    QVERIFY(privateFile(path, InstanceGrantConfigurationCodec::encode(configuration)));
    QVERIFY(QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ReadGroup));
    QVERIFY(!service.authorize(context));
    QVERIFY(QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner));
    QVERIFY(QFile::setPermissions(directory.path(), QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner | QFileDevice::ReadOther));
    QVERIFY(!service.authorize(context));
    QVERIFY(QFile::setPermissions(directory.path(), QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
    const auto link = QDir(directory.path()).filePath(QStringLiteral("link.json"));
    QCOMPARE(::symlink(QFile::encodeName(path).constData(), QFile::encodeName(link).constData()), 0);
    QVERIFY(!DeploymentInstanceGrantProvider::protectedFileReader(link)());
    const auto alias = QDir(directory.path()).filePath(QStringLiteral("hard.json"));
    QCOMPARE(::link(QFile::encodeName(path).constData(), QFile::encodeName(alias).constData()), 0);
    QVERIFY(!service.authorize(context)); QVERIFY(QFile::remove(alias));
    QVERIFY(privateFile(path, QByteArray(InstanceGrantConfigurationCodec::MaximumBytes + 1, ' ')));
    QVERIFY(!service.authorize(context));
    QVERIFY(QFile::remove(path)); QVERIFY(!service.authorize(context));
#endif
}

QTEST_GUILESS_MAIN(TestPackageOperationAuthorization)
#include "test_package_operation_authorization.moc"
