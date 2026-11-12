#include "powercommscada/persistence/mysql/MySqlEventInboxRepository.h"
#include "powercommscada/project/EventInputPackageCodec.h"
#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"
#include "powercommscada/persistence/mysql/MySqlAuthorizationRepository.h"
#include "powercommscada/persistence/mysql/MySqlIdentityRepository.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/persistence/mysql/MySqlProjectRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRevisionRepository.h"
#include "powercommscada/persistence/mysql/MySqlLogicalPointRepository.h"
#include "powercommscada/persistence/mysql/MySqlChannelRepository.h"
#include "powercommscada/persistence/mysql/MySqlNodeRuntimeArtifactRepository.h"
#include "powercommscada/persistence/mysql/MySqlPublicationTaskRepository.h"
#include "powercommscada/persistence/mysql/MySqlSessionRepository.h"
#include "powercommscada/persistence/mysql/MySqlPointCheckpointRepository.h"
#include "powercommscada/persistence/mysql/MySqlHistorySampleRepository.h"
#include "powercommscada/app/AuthenticationComposition.h"
#include "powercommscada/app/AuthenticationHttpApi.h"
#include "powercommscada/app/Application.h"
#include "powercommscada/app/SecretProvider.h"
#include "powercommscada/project/Project.h"
#include "powercommscada/project/DraftRuntimeModelService.h"
#include "powercommscada/project/PublicationPreparationWorker.h"
#include "powercommscada/identity/IdentityAccount.h"
#include "powercommscada/identity/Authorization.h"
#include "powercommscada/identity/AuthorizationModels.h"
#include "powercommscada/identity/AuthenticationService.h"
#include "powercommscada/identity/PasswordHasher.h"
#include "powercommscada/identity/Session.h"

#include <QCoreApplication>
#include <QDebug>
#include <QEventLoop>
#include <QJsonDocument>
#include <QJsonArray>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUrl>
#include <QUuid>
#include <QSet>
#include <QScopeGuard>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSqlError>

#include <memory>

using powercommscada::persistence::mysql::MySqlEventInboxRepository;
using powercommscada::project::EventInputPackageCodec;
using powercommscada::project::ProjectPackageImportMode;
using powercommscada::persistence::mysql::MySqlConnectionProbe;
using powercommscada::persistence::mysql::MySqlMigrationOptions;
using powercommscada::persistence::mysql::MySqlAuthorizationRepository;
using powercommscada::persistence::mysql::MySqlMigrationRunner;
using powercommscada::persistence::mysql::MySqlProbeConfig;
using powercommscada::persistence::mysql::MySqlIdentityRepository;
using powercommscada::persistence::mysql::MySqlProjectRepository;
using powercommscada::persistence::mysql::MySqlProjectRevisionRepository;
using powercommscada::persistence::mysql::MySqlLogicalPointRepository;
using powercommscada::persistence::mysql::MySqlChannelRepository;
using powercommscada::persistence::mysql::MySqlNodeRuntimeArtifactRepository;
using powercommscada::persistence::mysql::MySqlPublicationTaskRepository;
using powercommscada::persistence::mysql::MySqlSessionRepository;
using powercommscada::persistence::mysql::MySqlPointCheckpointRepository;
using powercommscada::persistence::mysql::MySqlHistorySampleRepository;
using powercommscada::persistence::mysql::loadMySqlMigrations;
using powercommscada::project::Project;
using powercommscada::project::ProjectStatus;
using powercommscada::identity::LoginIdentityRecord;
using powercommscada::identity::AuthorizationEvaluator;
using powercommscada::identity::ResourceContext;
using powercommscada::identity::RoleDefinition;
using powercommscada::identity::ScopeType;
using powercommscada::identity::SubjectRoleScopeBinding;
using powercommscada::identity::SubjectType;
using powercommscada::identity::PasswordHasher;
using powercommscada::identity::normalizeUsername;
using powercommscada::identity::AuthenticationOutcome;
using powercommscada::identity::AuthenticationRequest;
using powercommscada::identity::AuthenticationService;
using powercommscada::identity::BoundedPasswordVerificationExecutor;
using powercommscada::identity::IPasswordPepperProvider;
using powercommscada::identity::LoginAttemptLimiter;
using powercommscada::identity::SessionState;
using powercommscada::identity::SessionTokenService;
using powercommscada::identity::WorkspaceDefinition;
using powercommscada::app::AppConfig;
using powercommscada::app::EnvironmentSecretProvider;
using powercommscada::app::createMySqlAuthenticationWorker;

namespace {

constexpr int kSkipped = 77;

class IntegrationPepperProvider final : public IPasswordPepperProvider
{
public:
    std::optional<QByteArray> resolve(QStringView pepperRef) const override
    {
        if (pepperRef != QStringLiteral("identity.password.pepper.v1"))
            return std::nullopt;
        return QByteArrayLiteral("integration-test-pepper-not-for-production");
    }
};

struct HttpResult
{
    int status = 0;
    QByteArray body;
    QList<QPair<QByteArray, QByteArray>> headers;
    bool completed = false;
};

HttpResult sendHttp(QNetworkAccessManager *client, const QByteArray &method,
                    const QUrl &url, const QByteArray &body = {},
                    const QList<QPair<QByteArray, QByteArray>> &headers = {})
{
    QNetworkRequest request(url);
    for (const auto &header : headers)
        request.setRawHeader(header.first, header.second);
    QNetworkReply *reply = client->sendCustomRequest(request, method, body);
    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    timeout.start(10000);
    loop.exec();

    HttpResult result;
    result.completed = reply->isFinished();
    if (result.completed) {
        result.status = reply->attribute(
            QNetworkRequest::HttpStatusCodeAttribute).toInt();
        result.body = reply->readAll();
        result.headers = reply->rawHeaderPairs();
    } else {
        reply->abort();
    }
    reply->deleteLater();
    return result;
}

QByteArray cookieFromResponse(const HttpResult &response, QByteArrayView name)
{
    const QByteArray prefix = QByteArray(name.data(), name.size()) + '=';
    for (const auto &header : response.headers) {
        if (header.first.compare(QByteArrayLiteral("Set-Cookie"),
                                 Qt::CaseInsensitive) != 0) {
            continue;
        }
        const QByteArray pair = header.second.first(header.second.indexOf(';'));
        if (pair.startsWith(prefix))
            return pair;
    }
    return {};
}

bool requiredEnvironmentIsSet()
{
    return qEnvironmentVariableIsSet("POWERCOMMSCADA_TEST_MYSQL_DATABASE")
        && qEnvironmentVariableIsSet("POWERCOMMSCADA_TEST_MYSQL_USERNAME");
}

}  // namespace

int main(int argc, char *argv[])
{
    QCoreApplication application(argc, argv);

    const bool driverRequired =
        qEnvironmentVariableIntValue("POWERCOMMSCADA_REQUIRE_QMYSQL") == 1;
    if (!MySqlConnectionProbe::isDriverAvailable()) {
        if (driverRequired) {
            qCritical() << "QMYSQL 驱动被配置为必需，但 Qt 未能加载该插件";
            return 1;
        }
        qInfo() << "跳过 MySQL 探针：QMYSQL 驱动未配置";
        return kSkipped;
    }

    if (!requiredEnvironmentIsSet()) {
        qInfo() << "QMYSQL 已加载；未设置测试数据库账号环境变量，跳过实库连接";
        return kSkipped;
    }

    MySqlProbeConfig config;
    config.host = qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_HOST",
                                       QStringLiteral("127.0.0.1"));
    config.port = static_cast<quint16>(
        qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT") > 0
            ? qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT")
            : 3306);
    config.databaseName = qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    config.username = qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_USERNAME");

    const auto result = MySqlConnectionProbe::run(
        config, qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_PASSWORD"));
    if (!result) {
        qCritical().noquote() << result.error().userMessage
                              << "(" << result.error().diagnosticCode << ")";
        return 1;
    }

    const auto &report = result.value();
    if (report.runtime.serverVersion.isEmpty() || report.runtime.charset.isEmpty()
        || !report.capabilities.preparedStatements || !report.capabilities.transactions) {
        qCritical() << "MySQL 探针未得到首版所需的版本、字符集、预处理或事务能力";
        return 1;
    }

    qInfo().noquote() << QStringLiteral("MySQL probe ok: server=%1 charset=%2 isolation=%3")
                             .arg(report.runtime.serverVersion, report.runtime.charset,
                                  report.transactionIsolation);

    if (qEnvironmentVariableIntValue(
            "POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION") == 1) {
        const auto catalog = loadMySqlMigrations();
        if (!catalog) {
            qCritical().noquote() << catalog.error().userMessage
                                  << "(" << catalog.error().diagnosticCode << ")";
            return 1;
        }
        MySqlMigrationOptions options;
        options.connection = config;
        options.actor = QStringLiteral("integration-test");
        options.backupConfirmed = true;
        const auto throughV12 = catalog.value().mid(0, 12);
        const auto initial = MySqlMigrationRunner::apply(
            options, qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_PASSWORD"),
            throughV12);
        if (!initial || initial.value().versionAfter != 12) {
            qCritical() << "MySQL v12 迁移前置验证失败";
            return 1;
        }
        const auto migration = MySqlMigrationRunner::apply(
            options, qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_PASSWORD"),
            catalog.value());
        if (!migration) {
            qCritical().noquote()
                << migration.error().userMessage
                << "(" << migration.error().diagnosticCode << ")";
            return 1;
        }
        const auto repeat = MySqlMigrationRunner::apply(
            options, qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_PASSWORD"),
            catalog.value());
        if (migration.value().versionAfter != catalog.value().constLast().logicalVersion
            || !repeat || repeat.value().versionAfter != catalog.value().constLast().logicalVersion) {
            qCritical() << "MySQL schema 未到达当前迁移目录版本";
            return 1;
        }

        auto repositoryResult = MySqlProjectRepository::connect(
            config, qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_PASSWORD"));
        if (!repositoryResult) {
            qCritical().noquote() << repositoryResult.error().userMessage
                                  << "(" << repositoryResult.error().diagnosticCode << ")";
            return 1;
        }
        std::unique_ptr<MySqlProjectRepository> repository =
            repositoryResult.takeValue();
        const QString projectId =
            QStringLiteral("repo-it-%1")
                .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        Project candidate;
        candidate.projectId = projectId;
        candidate.name = QStringLiteral("集成测试工程");
        candidate.status = ProjectStatus::PendingActivation;

        const auto created = repository->create(candidate);
        if (!created || created.value().rowVersion != 1
            || !created.value().createdAtUtc.isValid()) {
            qCritical() << "MySQL Project Repository 创建/时间语义验证失败";
            return 1;
        }
        const auto duplicate = repository->create(candidate);
        if (duplicate
            || duplicate.error().code != powercommscada::persistence::DbErrorCode::Conflict) {
            qCritical() << "MySQL Project Repository 未拒绝重复稳定 ID";
            return 1;
        }
        {
            auto connected = MySqlEventInboxRepository::connect(config,qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_PASSWORD"));
            if (!connected) return 1;
            auto inbox = connected.takeValue();
            powercommscada::event::EventInputBatch batch{projectId,QStringLiteral("event-node"),QStringLiteral("event-stream"),{}};
            for (int i=1;i<=50;++i) batch.events.append(QJsonObject{
                {"eventId",QStringLiteral("event-%1").arg(i)},{"sequence",QString::number(i)},
                {"eventKind","pointTransition"},{"effectiveConfigRevision","revision-old"},
                {"pointId","point-1"},{"bindingId","binding-1"},{"channelId","input"},
                {"sourceGeneration","1"},{"sourceEventId",QJsonValue::Null},{"sourceSequence",QJsonValue::Null},
                {"origin","live"},{"value",QJsonObject{{"kind","singlePoint"},{"value",bool(i%2)}}},
                {"quality",QJsonObject{{"validity","good"},{"freshness","fresh"},{"test",false},
                    {"substituted",false},{"raw",QJsonValue::Null}}},
                {"sourceTime",QJsonValue::Null},{"receivedTime",QJsonObject{{"seconds","1700000000"},{"nanos",0}}}});
            const auto first = inbox->persist(batch);
            const auto retry = inbox->persist(batch);
            if (!first || !retry || first.value().nextSequence!=51 || retry.value().nextSequence!=51) {
                qCritical()<<"Event transaction or retry failed";return 1;
            }
            const auto encoded = EventInputPackageCodec::encode(batch);
            std::optional<powercommscada::event::EventInputBatch> decoded;
            if (encoded.isEmpty() || !EventInputPackageCodec::decode(encoded,ProjectPackageImportMode::BackupRestore,&decoded)
                || !decoded || decoded->events != batch.events
                || !EventInputPackageCodec::decode(encoded,ProjectPackageImportMode::Clone,&decoded) || decoded) return 1;
            auto conflict = batch;
            auto altered=conflict.events[0].toObject();altered.insert("channelId","wrong");conflict.events[0]=altered;
            if (inbox->persist(conflict)) return 1;
            auto gap=batch;gap.events=QJsonArray{batch.events.last()};
            altered=gap.events[0].toObject();altered.insert("sequence","52");altered.insert("eventId","event-52");gap.events[0]=altered;
            if(inbox->persist(gap)) return 1;
            inbox.reset();
            connected = MySqlEventInboxRepository::connect(config,qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_PASSWORD"));
            if (!connected) return 1;
            inbox=connected.takeValue();
            const auto retained = inbox->read(projectId,u"event-node",u"event-stream",0,100);
            if(!retained || retained.value()!=batch.events || !inbox->persist(batch)) return 1;
            // A later invalid event rolls back the preceding valid insert in the same batch.
            auto invalid=batch;invalid.events={};
            altered=batch.events.last().toObject();altered.insert("sequence","51");altered.insert("eventId","event-51");invalid.events.append(altered);
            altered.insert("sequence","52");altered.insert("eventId","event-1");invalid.events.append(altered);
            if(inbox->persist(invalid)) return 1;
            const auto afterFailure=inbox->read(projectId,u"event-node",u"event-stream",50,100);
            if(!afterFailure || !afterFailure.value().isEmpty()) return 1;
            qInfo()<<"Event inbox: durable retry, identity conflict, gap, rollback, reopen and backup roundtrip passed";
        }
        auto checkpointRepositoryResult = MySqlPointCheckpointRepository::connect(
            config, qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_PASSWORD"));
        if (!checkpointRepositoryResult) {
            qCritical() << "MySQL 点值检查点仓储连接失败"
                        << checkpointRepositoryResult.error().diagnosticCode;
            return 1;
        }
        auto checkpoints = checkpointRepositoryResult.takeValue();
        powercommscada::realtime::PointPartitionSnapshot checkpointImage;
        checkpointImage.identity = {projectId, QStringLiteral("node-checkpoint"),
            QStringLiteral("instance-checkpoint"), QStringLiteral("revision-checkpoint"),
            QStringLiteral("stream-checkpoint")};
        checkpointImage.snapshotId = QStringLiteral("snapshot-checkpoint-1");
        checkpointImage.sessionEpoch = 1;
        checkpointImage.nextSequence = 17;
        powercommscada::realtime::PointCheckpoint firstCheckpoint;
        if (!powercommscada::realtime::makePointCheckpoint(
                checkpointImage, &firstCheckpoint)
            || !checkpoints->replace(firstCheckpoint, std::nullopt)) {
            qCritical() << "MySQL 首次检查点保存失败";
            return 1;
        }
        const auto loadedCheckpoint = checkpoints->load(
            projectId, QStringLiteral("node-checkpoint"));
        if (!loadedCheckpoint || !loadedCheckpoint.value()
            || loadedCheckpoint.value()->checkpointId != firstCheckpoint.checkpointId) {
            qCritical() << "MySQL 检查点读取或完整性验证失败";
            return 1;
        }
        checkpointImage.snapshotId = QStringLiteral("snapshot-checkpoint-2");
        checkpointImage.nextSequence = 18;
        powercommscada::realtime::PointCheckpoint secondCheckpoint;
        if (!powercommscada::realtime::makePointCheckpoint(
                checkpointImage, &secondCheckpoint)) {
            qCritical() << "第二份检查点编码失败";
            return 1;
        }
        const auto staleCheckpointWrite = checkpoints->replace(
            secondCheckpoint, QStringLiteral("wrong-checkpoint-id"));
        if (staleCheckpointWrite
            || staleCheckpointWrite.error().code
                != powercommscada::persistence::DbErrorCode::InvalidData) {
            qCritical() << "MySQL 检查点未拒绝无效期望 ID";
            return 1;
        }
        const auto wrongCheckpointId = QString(64, QLatin1Char('0'));
        const auto conflictingWrite = checkpoints->replace(
            secondCheckpoint, wrongCheckpointId);
        if (conflictingWrite
            || conflictingWrite.error().code
                != powercommscada::persistence::DbErrorCode::Conflict) {
            qCritical() << "MySQL 检查点未拒绝过期版本";
            return 1;
        }
        if (!checkpoints->replace(
                secondCheckpoint, firstCheckpoint.checkpointId)) {
            qCritical() << "MySQL 检查点乐观替换失败";
            return 1;
        }
        const auto afterCheckpoint = checkpoints->load(
            projectId, QStringLiteral("node-checkpoint"));
        if (!afterCheckpoint || !afterCheckpoint.value()
            || afterCheckpoint.value()->checkpointId != secondCheckpoint.checkpointId
            || afterCheckpoint.value()->nextSequence != 18) {
            qCritical() << "MySQL 检查点替换结果错误";
            return 1;
        }
        auto historyResult = MySqlHistorySampleRepository::connect(
            config, qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_PASSWORD"));
        if (!historyResult) {
            qCritical() << "MySQL 历史样本仓储连接失败"
                        << historyResult.error().diagnosticCode;
            return 1;
        }
        auto historyRepository = historyResult.takeValue();
        powercommscada::history::HistorySample sample;
        sample.identity = {projectId, QStringLiteral("node-history"),
            QStringLiteral("instance-history"), QStringLiteral("revision-history"),
            QStringLiteral("stream-history")};
        sample.sessionEpoch = 3;
        sample.sequence = 9007199254740993ULL;
        sample.point.pointId = QStringLiteral("point-history");
        sample.point.bindingId = QStringLiteral("binding-history");
        sample.point.channelId = QStringLiteral("channel-history");
        sample.point.sourceGeneration = 4;
        sample.point.value = quint64{9007199254740997ULL};
        sample.point.quality.validity = powercommscada::realtime::Validity::Suspect;
        sample.point.sourceTime = powercommscada::realtime::SourceInstant{
            {101, 125000000}, powercommscada::realtime::TimePrecision::Millisecond,
            false};
        sample.point.receivedTime = {102, 987654321};
        if (!historyRepository->appendBatch({sample})
            || !historyRepository->appendBatch({sample})) {
            qCritical() << "MySQL 历史样本写入或同内容重试失败";
            return 1;
        }
        const auto samples = historyRepository->query(projectId,
            QStringLiteral("point-history"), {102, 0}, {103, 0}, 10);
        if (!samples || samples.value().size() != 1
            || samples.value().first().sequence != sample.sequence
            || std::get<quint64>(samples.value().first().point.value)
                != std::get<quint64>(sample.point.value)
            || samples.value().first().point.receivedTime.nanos != 987654321
            || !samples.value().first().point.sourceTime
            || samples.value().first().point.sourceTime->trusted) {
            qCritical() << "MySQL 历史样本往返丢失类型或双时标";
            return 1;
        }
        auto changedHistorySample = sample;
        changedHistorySample.point.value = quint64{9007199254740998ULL};
        const auto conflict = historyRepository->appendBatch({changedHistorySample});
        if (conflict || conflict.error().code
                != powercommscada::persistence::DbErrorCode::Conflict) {
            qCritical() << "MySQL 历史样本未拒绝同键异内容";
            return 1;
        }
        auto later = sample;
        later.sequence += 1;
        later.point.receivedTime.nanos += 1;
        const auto partial = historyRepository->appendBatch(
            {later, changedHistorySample});
        const auto afterRollback = historyRepository->query(projectId,
            QStringLiteral("point-history"), {102, 0}, {103, 0}, 10);
        if (partial || partial.error().code
                != powercommscada::persistence::DbErrorCode::Conflict
            || !afterRollback || afterRollback.value().size() != 1) {
            qCritical() << "MySQL 历史样本批次冲突后未整体回滚";
            return 1;
        }
        const auto exclusive = historyRepository->query(projectId,
            QStringLiteral("point-history"), {102, 0}, {102, 987654321}, 10);
        if (!exclusive || !exclusive.value().isEmpty()) {
            qCritical() << "MySQL 历史查询上界不是排他的";
            return 1;
        }
        auto sameTime = sample;
        sameTime.sequence += 1;
        sameTime.point.value = quint64{9007199254740999ULL};
        if (!historyRepository->appendBatch({sameTime})) {
            qCritical() << "MySQL 同接收时标历史样本追加失败";
            return 1;
        }
        const auto firstPage = historyRepository->query(projectId,
            QStringLiteral("point-history"), {102, 0}, {103, 0}, 1);
        const powercommscada::history::HistorySampleCursor cursor{
            sample.point.receivedTime, sample.identity.nodeId,
            sample.identity.instanceId, sample.identity.streamId,
            sample.sessionEpoch, sample.sequence};
        const auto secondPage = historyRepository->query(projectId,
            QStringLiteral("point-history"), {102, 0}, {103, 0}, 1, cursor);
        if (!firstPage || firstPage.value().size() != 1
            || firstPage.value().first().sequence != sample.sequence
            || !secondPage || secondPage.value().size() != 1
            || secondPage.value().first().sequence != sameTime.sequence
            || secondPage.value().first().point.receivedTime.nanos
                != sample.point.receivedTime.nanos) {
            qCritical() << "MySQL 同接收时标历史游标续读不完整";
            return 1;
        }

        const auto renamed = repository->rename(projectId, 1,
                                                 QStringLiteral("重命名后的工程"));
        if (!renamed || renamed.value().rowVersion != 2
            || renamed.value().name != QStringLiteral("重命名后的工程")) {
            qCritical() << "MySQL Project Repository 乐观更新验证失败";
            return 1;
        }
        const auto stale = repository->rename(projectId, 1,
                                               QStringLiteral("过期写入"));
        if (stale
            || stale.error().code != powercommscada::persistence::DbErrorCode::Conflict) {
            qCritical() << "MySQL Project Repository 未拒绝过期 rowVersion";
            return 1;
        }
        const auto missing = repository->findById(QStringLiteral("missing-project"));
        if (!missing || missing.value().has_value()) {
            qCritical() << "MySQL Project Repository 未正确返回不存在记录";
            return 1;
        }

        auto revisionRepositoryResult = MySqlProjectRevisionRepository::connect(
            config, qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_PASSWORD"));
        if (!revisionRepositoryResult) {
            qCritical() << "MySQL 工程修订仓储连接失败"
                        << revisionRepositoryResult.error().diagnosticCode;
            return 1;
        }
        auto revisions = revisionRepositoryResult.takeValue();
        powercommscada::project::ProjectRevision firstDraft;
        firstDraft.revisionId = QStringLiteral("revision-it-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        firstDraft.projectId = projectId;
        firstDraft.changeNote = QStringLiteral("首次草稿");
        const auto firstRevision = revisions->createDraft(firstDraft, 2, 0);
        const auto projectAfterDraft = repository->findById(projectId);
        if (!firstRevision || firstRevision.value().revisionNumber != 1
            || firstRevision.value().status
                   != powercommscada::project::ProjectRevisionStatus::Draft
            || !projectAfterDraft || !projectAfterDraft.value()
            || projectAfterDraft.value()->rowVersion != 3
            || !projectAfterDraft.value()->activeRevisionId.isEmpty()) {
            qCritical() << "MySQL 草稿创建错误或修改了活动修订";
            return 1;
        }
        const auto staleDraft = revisions->createDraft(firstDraft, 2, 0);
        if (staleDraft || staleDraft.error().code
                              != powercommscada::persistence::DbErrorCode::Conflict) {
            qCritical() << "MySQL 草稿创建未拒绝过期工程版本";
            return 1;
        }
        const auto updatedNote = revisions->updateDraftNote(
            firstDraft.revisionId, 1, QStringLiteral("修订说明已更新"));
        const auto staleNote = revisions->updateDraftNote(
            firstDraft.revisionId, 1, QStringLiteral("过期说明"));
        if (!updatedNote || updatedNote.value().rowVersion != 2
            || staleNote || staleNote.error().code
                                != powercommscada::persistence::DbErrorCode::Conflict) {
            qCritical() << "MySQL 草稿说明乐观版本校验失败";
            return 1;
        }
        powercommscada::project::ProjectRevision secondDraft;
        secondDraft.revisionId = QStringLiteral("revision-it-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        secondDraft.projectId = projectId;
        secondDraft.basedOnRevisionId = firstDraft.revisionId;
        secondDraft.changeNote = QStringLiteral("第二版草稿");
        const auto secondRevision = revisions->createDraft(secondDraft, 3, 2);
        const auto latestRevision = revisions->latestForProject(projectId);
        const auto projectAfterSecondDraft = repository->findById(projectId);
        if (!secondRevision || secondRevision.value().revisionNumber != 2
            || !latestRevision || !latestRevision.value()
            || latestRevision.value()->revisionId != secondDraft.revisionId
            || !projectAfterSecondDraft || !projectAfterSecondDraft.value()
            || projectAfterSecondDraft.value()->rowVersion != 4
            || !projectAfterSecondDraft.value()->activeRevisionId.isEmpty()) {
            qCritical() << "MySQL 修订序号/基线/活动版本边界失败";
            return 1;
        }
        const auto initialDraftList = revisions->listCurrentDrafts(projectId);
        const auto initialListProject = repository->findById(projectId);
        if (!initialDraftList || initialDraftList.value().projectRowVersion != 4
            || !initialDraftList.value().activeRevisionId.isEmpty()
            || initialDraftList.value().drafts.size() != 1
            || initialDraftList.value().drafts.first().revisionId != firstDraft.revisionId
            || initialDraftList.value().drafts.first().changeNote != QStringLiteral("修订说明已更新")
            || initialDraftList.value().nextBeforeRevisionNumber != 0
            || !initialListProject || !initialListProject.value()
            || !(initialListProject.value() == projectAfterSecondDraft.value())) {
            qCritical() << "MySQL 草稿发现未按当前空基线精确过滤，或读取修改了工程";
            return 1;
        }
        Project otherProject;
        otherProject.projectId = QStringLiteral("other-it-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        otherProject.name = QStringLiteral("其他工程");
        if (!repository->create(otherProject)) {
            qCritical() << "无法创建跨工程基线测试项目";
            return 1;
        }
        powercommscada::project::ProjectRevision crossProject = secondDraft;
        crossProject.revisionId = QStringLiteral("revision-it-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        crossProject.projectId = otherProject.projectId;
        const auto rejectedBase = revisions->createDraft(crossProject, 1, 1);
        if (rejectedBase || rejectedBase.error().code
                                != powercommscada::persistence::DbErrorCode::InvalidData) {
            qCritical() << "MySQL 允许跨工程引用基线修订";
            return 1;
        }

        auto pointRepositoryResult = MySqlLogicalPointRepository::connect(
            config, qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_PASSWORD"));
        if (!pointRepositoryResult) {
            qCritical() << "MySQL 逻辑点仓储连接失败"
                        << pointRepositoryResult.error().diagnosticCode;
            return 1;
        }
        auto points = pointRepositoryResult.takeValue();
        powercommscada::project::LogicalPoint point;
        point.projectId = projectId;
        point.revisionId = firstDraft.revisionId;
        point.pointId = QStringLiteral("point-it-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        point.type = powercommscada::project::LogicalPointType::DoublePoint;
        point.name = QStringLiteral("断路器位置");
        point.historyPolicy = powercommscada::history::HistoryRecordPolicy{};
        point.historyPolicy->periodicMillis = 1000;
        const auto createdPoint = points->createInDraft(point, 2);
        const auto revisionAfterPoint = revisions->findById(firstDraft.revisionId);
        if (!createdPoint || createdPoint.value().rowVersion != 1
            || createdPoint.value().type != powercommscada::project::LogicalPointType::DoublePoint
            || createdPoint.value().historyPolicy != point.historyPolicy
            || !revisionAfterPoint || !revisionAfterPoint.value()
            || revisionAfterPoint.value()->rowVersion != 3) {
            qCritical() << "MySQL 草稿逻辑点创建/修订版本递增失败"
                        << (createdPoint ? QStringLiteral("created")
                                         : createdPoint.error().diagnosticCode)
                        << (revisionAfterPoint && revisionAfterPoint.value()
                                ? revisionAfterPoint.value()->rowVersion : 0);
            return 1;
        }
        const auto stalePointCreate = points->createInDraft(point, 2);
        if (stalePointCreate || stalePointCreate.error().code
                                    != powercommscada::persistence::DbErrorCode::Conflict) {
            qCritical() << "MySQL 逻辑点创建未拒绝过期修订版本";
            return 1;
        }
        const auto listedPoints = points->list(firstDraft.revisionId, {}, {}, 1);
        const auto afterPoint = points->list(firstDraft.revisionId, point.pointId, {}, 1);
        const auto emptyRevisionPoints = points->list(QStringLiteral("missing-draft"), {}, {}, 1);
        const auto unboundChannelPoints = points->list(firstDraft.revisionId, {}, QStringLiteral("missing-channel"), 1);
        const auto invalidPointLimit = points->list(firstDraft.revisionId, {}, {}, 102);
        const auto zeroPointLimit = points->list(firstDraft.revisionId, {}, {}, 0);
        if (!listedPoints || listedPoints.value().size() != 1
            || !(listedPoints.value().first() == createdPoint.value())
            || !afterPoint || !afterPoint.value().isEmpty()
            || !emptyRevisionPoints || !emptyRevisionPoints.value().isEmpty()
            || !unboundChannelPoints || !unboundChannelPoints.value().isEmpty()
            || invalidPointLimit || zeroPointLimit) {
            qCritical() << "MySQL 逻辑点列表首游标、空页、类型化参数或有界分页失败";
            return 1;
        }
        point.name = QStringLiteral("重命名的断路器位置");
        point.historyPolicy->maximumGapMillis = 5000;
        const auto updatedPoint = points->updateInDraft(point, 3, 1);
        const auto stalePointUpdate = points->updateInDraft(point, 3, 1);
        if (!updatedPoint || updatedPoint.value().rowVersion != 2
            || updatedPoint.value().name != point.name || stalePointUpdate
            || updatedPoint.value().historyPolicy != point.historyPolicy
            || stalePointUpdate.error().code
                   != powercommscada::persistence::DbErrorCode::Conflict) {
            qCritical() << "MySQL 逻辑点修改/并发冲突失败";
            return 1;
        }
        auto wrongProjectPoint = point;
        wrongProjectPoint.projectId = otherProject.projectId;
        wrongProjectPoint.pointId += QStringLiteral("-other");
        const auto wrongProject = points->createInDraft(wrongProjectPoint, 4);
        if (wrongProject || wrongProject.error().code
                                != powercommscada::persistence::DbErrorCode::InvalidData) {
            qCritical() << "MySQL 逻辑点允许跨工程修订引用";
            return 1;
        }
        const auto sameLogicalIdNewRevision = points->createInDraft(
            [&point, &secondDraft] {
                auto copy = point;
                copy.revisionId = secondDraft.revisionId;
                return copy;
            }(), 1);
        const auto projectAfterPointEdits = repository->findById(projectId);
        if (!sameLogicalIdNewRevision || !projectAfterPointEdits
            || !projectAfterPointEdits.value()
            || !projectAfterPointEdits.value()->activeRevisionId.isEmpty()) {
            qCritical() << "逻辑点跨修订稳定身份或活动版本隔离失败";
            return 1;
        }
        auto channelRepositoryResult = MySqlChannelRepository::connect(
            config, qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_PASSWORD"));
        if (!channelRepositoryResult) {
            qCritical() << "MySQL 通道仓储连接失败"
                        << channelRepositoryResult.error().diagnosticCode;
            return 1;
        }
        auto channels = channelRepositoryResult.takeValue();
        powercommscada::project::Channel channel;
        channel.projectId = projectId;
        channel.revisionId = firstDraft.revisionId;
        channel.channelId = QStringLiteral("channel-it-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        channel.nodeId = QStringLiteral("node-simulated");
        channel.role = powercommscada::project::ChannelRole::Acquisition;
        channel.protocolId = QStringLiteral("iec104");
        powercommscada::project::Iec104ClientSettings iec104;
        iec104.remoteAddress = QStringLiteral("192.0.2.10");
        iec104.stationTimeZone = QStringLiteral("UTC");
        channel.iec104Client = iec104;
        const auto createdChannel = channels->createInDraft(channel, 4);
        const auto staleChannelCreate = channels->createInDraft(channel, 4);
        if (!createdChannel || createdChannel.value().rowVersion != 1
            || createdChannel.value().iec104Client != channel.iec104Client
            || staleChannelCreate || staleChannelCreate.error().code
                    != powercommscada::persistence::DbErrorCode::Conflict) {
            qCritical() << "MySQL 草稿通道创建/修订版本冲突失败"
                        << (createdChannel ? QStringLiteral("created")
                                           : createdChannel.error().diagnosticCode);
            return 1;
        }
        const auto listedChannels = channels->list(firstDraft.revisionId, {}, 1);
        const auto afterChannel = channels->list(firstDraft.revisionId, channel.channelId, 1);
        const auto emptyRevisionChannels = channels->list(QStringLiteral("missing-draft"), {}, 1);
        const auto invalidChannelLimit = channels->list(firstDraft.revisionId, {}, 102);
        if (!listedChannels || listedChannels.value().size() != 1
            || listedChannels.value().first().channelId != channel.channelId
            || listedChannels.value().first().iec104Client != channel.iec104Client
            || !afterChannel || !afterChannel.value().isEmpty()
            || !emptyRevisionChannels || !emptyRevisionChannels.value().isEmpty()
            || invalidChannelLimit) {
            qCritical() << "MySQL 通道列表首游标/分页/类型化参数失败";
            return 1;
        }
        channel.role = powercommscada::project::ChannelRole::Bidirectional;
        channel.iec104Client->remoteAddress = QStringLiteral("192.0.2.11");
        const auto updatedChannel = channels->updateInDraft(channel, 5, 1);
        const auto staleChannelUpdate = channels->updateInDraft(channel, 5, 1);
        if (!updatedChannel || updatedChannel.value().rowVersion != 2
            || updatedChannel.value().role != channel.role
            || updatedChannel.value().iec104Client != channel.iec104Client
            || staleChannelUpdate
            || staleChannelUpdate.error().code
                   != powercommscada::persistence::DbErrorCode::Conflict) {
            qCritical() << "MySQL 草稿通道修改/并发冲突失败";
            return 1;
        }
        auto wrongProjectChannel = channel;
        wrongProjectChannel.projectId = otherProject.projectId;
        wrongProjectChannel.channelId += QStringLiteral("-other");
        const auto rejectedChannel = channels->createInDraft(wrongProjectChannel, 6);
        if (rejectedChannel || rejectedChannel.error().code
                                   != powercommscada::persistence::DbErrorCode::InvalidData) {
            qCritical() << "MySQL 通道允许跨工程修订引用";
            return 1;
        }
        auto invalidConfigChannel = channel;
        invalidConfigChannel.iec104Client->remoteAddress =
            QStringLiteral("not-an-ip");
        const auto invalidConfig = channels->updateInDraft(
            invalidConfigChannel, 6, 2);
        if (invalidConfig || invalidConfig.error().code
                                 != powercommscada::persistence::DbErrorCode::InvalidData) {
            qCritical() << "MySQL 通道允许无效 IEC 104 Client 参数";
            return 1;
        }
        powercommscada::project::ProjectRevision inheritedDraft;
        inheritedDraft.revisionId = QStringLiteral("revision-it-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        inheritedDraft.projectId = projectId;
        inheritedDraft.basedOnRevisionId = firstDraft.revisionId;
        inheritedDraft.changeNote = QStringLiteral("从已有点位的修订继承");
        const auto inheritedRevision = revisions->createDraft(inheritedDraft, 4, 6);
        const auto inheritedPoint = points->find(inheritedDraft.revisionId, point.pointId);
        const auto inheritedChannel = channels->find(inheritedDraft.revisionId, channel.channelId);
        if (!inheritedRevision || inheritedRevision.value().revisionNumber != 3
            || !inheritedPoint || !inheritedPoint.value()
            || inheritedPoint.value()->name != point.name
            || inheritedPoint.value()->type != point.type
            || inheritedPoint.value()->historyPolicy != point.historyPolicy
            || inheritedPoint.value()->rowVersion != 1
            || !inheritedChannel || !inheritedChannel.value()
            || inheritedChannel.value()->role != channel.role
            || inheritedChannel.value()->iec104Client != channel.iec104Client
            || inheritedChannel.value()->rowVersion != 1) {
            qCritical() << "新草稿未继承基线通道/逻辑点快照";
            return 1;
        }
        auto branchPoint = *inheritedPoint.value();
        branchPoint.name = QStringLiteral("分支草稿中的名称");
        const auto changedBranch = points->updateInDraft(branchPoint, 1, 1);
        auto branchChannel = *inheritedChannel.value();
        branchChannel.nodeId = QStringLiteral("node-branch");
        const auto changedBranchChannel = channels->updateInDraft(branchChannel, 2, 1);
        const auto unchangedBase = points->find(firstDraft.revisionId, point.pointId);
        const auto unchangedBaseChannel = channels->find(firstDraft.revisionId, channel.channelId);
        const auto staleBaseDraft = revisions->createDraft(
            powercommscada::project::ProjectRevision{
                QStringLiteral("revision-it-%1").arg(
                    QUuid::createUuid().toString(QUuid::WithoutBraces)),
                projectId, firstDraft.revisionId, 0,
                powercommscada::project::ProjectRevisionStatus::Draft,
                QStringLiteral("过期基线")}, 5, 5);
        const auto projectAfterInheritedDraft = repository->findById(projectId);
        if (!changedBranch || !changedBranchChannel
            || !unchangedBase || !unchangedBase.value()
            || unchangedBase.value()->name != point.name
            || !unchangedBaseChannel || !unchangedBaseChannel.value()
            || unchangedBaseChannel.value()->nodeId != channel.nodeId
            || staleBaseDraft || staleBaseDraft.error().code
                   != powercommscada::persistence::DbErrorCode::Conflict
            || !projectAfterInheritedDraft || !projectAfterInheritedDraft.value()
            || projectAfterInheritedDraft.value()->rowVersion != 5
            || !projectAfterInheritedDraft.value()->activeRevisionId.isEmpty()) {
            qCritical() << "基线点位隔离、基线版本冲突或活动版本边界失败";
            return 1;
        }
        // A saved native artifact must pass the same canonical Framework
        // validation as production. Preserve the complete empty model rather
        // than relying on the former schemaVersion-only fixture.
        const QByteArray runtimeModel = QJsonDocument(QJsonObject{
            {QStringLiteral("schemaVersion"), 6},
            {QStringLiteral("channelFailurePolicy"), 0},
            {QStringLiteral("forwardConflictPolicy"), 0},
            {QStringLiteral("channels"), QJsonArray{}},
            {QStringLiteral("points"), QJsonArray{}},
            {QStringLiteral("bindings"), QJsonArray{}},
            {QStringLiteral("mappings"), QJsonArray{}},
            {QStringLiteral("mappingGroups"), QJsonArray{}},
            {QStringLiteral("forwardRules"), QJsonArray{}},
        }).toJson(QJsonDocument::Compact);
        const auto savedRuntime = revisions->saveDraftForwardRuntimeModel(
            inheritedDraft.revisionId, 3, runtimeModel);
        const auto staleRuntime = revisions->saveDraftForwardRuntimeModel(
            inheritedDraft.revisionId, 3, runtimeModel);
        const auto invalidRuntime = revisions->saveDraftForwardRuntimeModel(
            inheritedDraft.revisionId, 4, QByteArrayLiteral("{\"schemaVersion\":5}"));
        if (!savedRuntime || savedRuntime.value().rowVersion != 4
            || !savedRuntime.value().hasCurrentForwardRuntimeArtifact()
            || savedRuntime.value().forwardRuntimeModelJson != runtimeModel
            || staleRuntime || staleRuntime.error().code
                   != powercommscada::persistence::DbErrorCode::Conflict
            || invalidRuntime || invalidRuntime.error().code
                   != powercommscada::persistence::DbErrorCode::InvalidData) {
            qCritical() << "MySQL 草稿运行工件保存、摘要或版本冲突失败";
            if (!savedRuntime)
                qCritical().noquote() << savedRuntime.error().diagnosticCode;
            return 1;
        }
        const auto invalidatedRuntime = revisions->updateDraftNote(
            inheritedDraft.revisionId, 4, QStringLiteral("修改说明使工件过期"));
        if (!invalidatedRuntime || invalidatedRuntime.value().rowVersion != 5
            || invalidatedRuntime.value().hasCurrentForwardRuntimeArtifact()) {
            qCritical() << "MySQL 草稿改动后运行工件未失效";
            return 1;
        }
        powercommscada::project::Iec104InputBinding input;
        input.bindingId = QStringLiteral("binding-it-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        input.channelId = channel.channelId;
        input.ioa = 512;
        input.typeId = 3;
        input.enabled = true;
        branchPoint.iec104Inputs.append(input);
        auto missingChannelPoint = branchPoint;
        missingChannelPoint.iec104Inputs.first().channelId =
            QStringLiteral("missing-channel");
        const auto rejectedInput = points->updateInDraft(
            missingChannelPoint, 5, 2);
        const auto storedInput = points->updateInDraft(branchPoint, 5, 2);
        const auto staleInput = points->updateInDraft(branchPoint, 5, 2);
        const auto originalPoint = points->find(firstDraft.revisionId, point.pointId);
        if (rejectedInput || rejectedInput.error().code
                                 != powercommscada::persistence::DbErrorCode::InvalidData
            || !storedInput || storedInput.value().iec104Inputs.size() != 1
            || storedInput.value().iec104Inputs.first() != input
            || staleInput || staleInput.error().code
                                 != powercommscada::persistence::DbErrorCode::Conflict
            || !originalPoint || !originalPoint.value()
            || !originalPoint.value()->iec104Inputs.isEmpty()) {
            qCritical() << "MySQL IEC 104 输入绑定引用、草稿写入或基线隔离失败";
            return 1;
        }
        powercommscada::project::ProjectRevision inputChild;
        inputChild.revisionId = QStringLiteral("revision-it-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        inputChild.projectId = projectId;
        inputChild.basedOnRevisionId = inheritedDraft.revisionId;
        inputChild.changeNote = QStringLiteral("验证输入绑定继承");
        const auto copiedInputRevision = revisions->createDraft(inputChild, 5, 6);
        const auto copiedInputPoint = points->find(inputChild.revisionId, point.pointId);
        if (!copiedInputRevision || !copiedInputPoint || !copiedInputPoint.value()
            || copiedInputPoint.value()->rowVersion != 1
            || copiedInputPoint.value()->iec104Inputs.size() != 1
            || copiedInputPoint.value()->iec104Inputs.first() != input) {
            qCritical() << "MySQL 派生草稿未继承 IEC 104 输入绑定"
                        << (copiedInputRevision ? QStringLiteral("revision-ok")
                                                : copiedInputRevision.error().diagnosticCode)
                        << (copiedInputPoint
                                ? QStringLiteral("point-read-ok")
                                : copiedInputPoint.error().diagnosticCode);
            return 1;
        }
        branchChannel.role = powercommscada::project::ChannelRole::Forward;
        const auto forwardOnlyChannel = channels->updateInDraft(branchChannel, 6, 2);
        const auto rejectedForwardInput = points->updateInDraft(
            storedInput.value(), 7, 3);
        if (!forwardOnlyChannel || rejectedForwardInput
            || rejectedForwardInput.error().code
                   != powercommscada::persistence::DbErrorCode::InvalidData) {
            qCritical() << "MySQL 输入绑定允许引用纯转发通道";
            return 1;
        }
        const auto sourceSnapshot = revisions->loadDraftRuntimeModelSource(
            inheritedDraft.revisionId);
        if (!sourceSnapshot || sourceSnapshot.value().revision.rowVersion != 7
            || sourceSnapshot.value().channels.size() != 1
            || sourceSnapshot.value().points.size() != 1
            || sourceSnapshot.value().points.first().iec104Inputs.size() != 1) {
            qCritical() << "MySQL 草稿运行模型来源快照不完整";
            return 1;
        }
        branchChannel.role = powercommscada::project::ChannelRole::Acquisition;
        branchChannel.enabled = true;
        const auto readyChannel = channels->updateInDraft(branchChannel, 7, 3);
        if (!readyChannel) {
            qCritical() << "MySQL 无法准备 IEC 104 输入通道";
            return 1;
        }
        const powercommscada::integration::forward_::FrameworkAppRuntimeModelBuilder builder;
        powercommscada::project::DraftRuntimeModelService modelService(*revisions, builder);
        const auto generated = modelService.generate(inheritedDraft.revisionId, 8);
#if defined(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
        const auto staleGenerated = modelService.generate(inheritedDraft.revisionId, 8);
        if (!generated || !generated.value().hasCurrentForwardRuntimeArtifact()
            || generated.value().rowVersion != 9 || staleGenerated
            || staleGenerated.error().code
                   != powercommscada::persistence::DbErrorCode::Conflict) {
            qCritical() << "MySQL 草稿运行模型生成或版本冲突失败"
                        << (generated ? QStringLiteral("generated")
                                      : generated.error().diagnosticCode);
            return 1;
        }
#else
        if (generated || generated.error().diagnosticCode
                             != QStringLiteral("FRAMEWORK_APP_BUILDER_UNAVAILABLE")) {
            qCritical() << "未链接 Framework/app 时运行模型生成未关闭";
            return 1;
        }
#endif
        const quint64 beforeSecondNode =
#if defined(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
            9;
#else
            8;
#endif
        auto secondChannel = branchChannel;
        secondChannel.channelId = QStringLiteral("channel-it-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        secondChannel.nodeId = QStringLiteral("node-branch-other");
        secondChannel.iec104Client->remoteAddress = QStringLiteral("192.0.2.12");
        const auto createdSecondChannel = channels->createInDraft(
            secondChannel, beforeSecondNode);
        auto secondPoint = branchPoint;
        secondPoint.pointId = QStringLiteral("point-it-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        secondPoint.type = powercommscada::project::LogicalPointType::SinglePoint;
        secondPoint.name = QStringLiteral("其他节点状态点");
        secondPoint.stateSemantics = powercommscada::project::SinglePointStateSemantics{
            QStringLiteral("未断线"), QStringLiteral("断线")};
        secondPoint.iec104Inputs.clear();
        secondPoint.iec104Inputs.append({
            QStringLiteral("binding-it-%1")
                .arg(QUuid::createUuid().toString(QUuid::WithoutBraces)),
            secondChannel.channelId, 513, 1, true});
        const auto createdSecondPoint = points->createInDraft(
            secondPoint, beforeSecondNode + 1);
        if (!createdSecondChannel || !createdSecondPoint
            || createdSecondPoint.value().stateSemantics != secondPoint.stateSemantics) {
            qCritical() << "MySQL 多节点草稿来源准备失败";
            return 1;
        }
        const auto twoPointRows = points->list(inheritedDraft.revisionId, {}, {}, 101);
        if (!twoPointRows || twoPointRows.value().size() != 2
            || twoPointRows.value()[0].pointId >= twoPointRows.value()[1].pointId) {
            qCritical() << "MySQL 多点列表未按稳定逻辑点 ID 排序";
            return 1;
        }
        const auto firstPointPage = points->list(inheritedDraft.revisionId, {}, {}, 1);
        const auto secondPointPage = points->list(inheritedDraft.revisionId,
            twoPointRows.value()[0].pointId, {}, 1);
        const auto ownChannelPoints = points->list(inheritedDraft.revisionId, {}, channel.channelId, 101);
        const auto otherChannelPoints = points->list(inheritedDraft.revisionId, {}, secondChannel.channelId, 101);
        if (!firstPointPage || firstPointPage.value().size() != 1
            || firstPointPage.value().first().pointId != twoPointRows.value()[0].pointId
            || !secondPointPage || secondPointPage.value().size() != 1
            || secondPointPage.value().first().pointId != twoPointRows.value()[1].pointId
            || !ownChannelPoints || ownChannelPoints.value().size() != 1
            || ownChannelPoints.value().first().pointId != point.pointId
            || ownChannelPoints.value().first().iec104Inputs.first() != input
            || !otherChannelPoints || otherChannelPoints.value().size() != 1
            || otherChannelPoints.value().first().pointId != secondPoint.pointId
            || otherChannelPoints.value().first().stateSemantics != secondPoint.stateSemantics) {
            qCritical() << "MySQL 逻辑点列表游标或通道过滤失败";
            return 1;
        }
        const auto nodeOneModel = modelService.buildForNode(
            inheritedDraft.revisionId, beforeSecondNode + 2,
            branchChannel.nodeId);
        const auto nodeTwoModel = modelService.buildForNode(
            inheritedDraft.revisionId, beforeSecondNode + 2,
            secondChannel.nodeId);
        auto artifactRepositoryResult = MySqlNodeRuntimeArtifactRepository::connect(
            config, qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_PASSWORD"));
        if (!artifactRepositoryResult) {
            qCritical() << "MySQL 节点工件仓储连接失败"
                        << artifactRepositoryResult.error().diagnosticCode;
            return 1;
        }
        auto artifacts = artifactRepositoryResult.takeValue();
        const auto revisionAfterNodeModels = revisions->findById(
            inheritedDraft.revisionId);
#if defined(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
        const auto staleNodeModel = modelService.buildForNode(
            inheritedDraft.revisionId, beforeSecondNode + 1,
            secondChannel.nodeId);
        if (!nodeOneModel || !nodeTwoModel
            || nodeOneModel.value().sourceRowVersion != beforeSecondNode + 2
            || nodeTwoModel.value().sourceRowVersion != beforeSecondNode + 2
            || nodeOneModel.value().modelSha256.size() != 64
            || nodeTwoModel.value().modelSha256.size() != 64
            || nodeOneModel.value().modelJson.contains(
                secondChannel.channelId.toUtf8())
            || nodeTwoModel.value().modelJson.contains(
                branchChannel.channelId.toUtf8())
            || !revisionAfterNodeModels || !revisionAfterNodeModels.value()
            || revisionAfterNodeModels.value()->rowVersion != beforeSecondNode + 2
            || revisionAfterNodeModels.value()->hasCurrentForwardRuntimeArtifact()
            || staleNodeModel || staleNodeModel.error().code
                                     != powercommscada::persistence::DbErrorCode::Conflict) {
            qCritical() << "MySQL 节点范围模型或来源版本隔离失败";
            return 1;
        }
        const auto savedOne = artifacts->saveFromDraft(nodeOneModel.value(), 0);
        const auto duplicateOne = artifacts->saveFromDraft(nodeOneModel.value(), 0);
        const auto savedTwo = artifacts->saveFromDraft(nodeTwoModel.value(), 0);
        const auto updatedOne = artifacts->saveFromDraft(nodeOneModel.value(), 1);
        const auto staleOne = artifacts->saveFromDraft(nodeOneModel.value(), 1);
        const auto readOne = artifacts->find(
            inheritedDraft.revisionId, branchChannel.nodeId);
        if (!savedOne || savedOne.value().rowVersion != 1
            || !savedOne.value().currentFor(beforeSecondNode + 2)
            || duplicateOne || duplicateOne.error().code
                                   != powercommscada::persistence::DbErrorCode::Conflict
            || !savedTwo || savedTwo.value().nodeId != secondChannel.nodeId
            || !updatedOne || updatedOne.value().rowVersion != 2
            || staleOne || staleOne.error().code
                               != powercommscada::persistence::DbErrorCode::Conflict
            || !readOne || !readOne.value()
            || readOne.value()->modelSha256 != nodeOneModel.value().modelSha256) {
            qCritical() << "MySQL 节点工件保存、幂等冲突或读取失败";
            return 1;
        }
        auto taskRepositoryResult = MySqlPublicationTaskRepository::connect(
            config, qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_PASSWORD"));
        if (!taskRepositoryResult) {
            qCritical() << "MySQL 发布任务仓储连接失败"
                        << taskRepositoryResult.error().diagnosticCode;
            return 1;
        }
        auto tasks = taskRepositoryResult.takeValue();
        const QString taskId = QStringLiteral("publication-it-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        const auto pending = tasks->createPending(
            taskId, *readOne.value(), QStringLiteral("user-it"), {}, true);
        const auto duplicateTask = tasks->createPending(
            taskId, *readOne.value(), QStringLiteral("user-it"), {}, true);
        const auto loadedTask = tasks->find(taskId);
        const auto currentSource = tasks->loadCurrentSource(taskId);
        powercommscada::project::PublicationTaskCreationRequest storedRequest;
        storedRequest.publicationId = QStringLiteral("publication-stored-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        storedRequest.projectId = projectId;
        storedRequest.revisionId = inheritedDraft.revisionId;
        storedRequest.nodeId = readOne.value()->nodeId;
        storedRequest.sourceRowVersion = readOne.value()->sourceRowVersion;
        storedRequest.artifactRowVersion = readOne.value()->rowVersion;
        storedRequest.activationRequired = true;
        const auto createdFromStored = tasks->createPendingFromStored(
            storedRequest, QStringLiteral("user-it"));
        storedRequest.artifactRowVersion += 1;
        const auto staleStored = tasks->createPendingFromStored(
            storedRequest, QStringLiteral("user-it"));
        const QString noActivationId = QStringLiteral("publication-no-activation-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        const auto noActivation = tasks->createPending(
            noActivationId, *readOne.value(), QStringLiteral("user-it"), {}, false);
        const auto wrongBaseline = tasks->createPending(
            QStringLiteral("publication-wrong-baseline-%1")
                .arg(QUuid::createUuid().toString(QUuid::WithoutBraces)),
            *readOne.value(), QStringLiteral("user-it"),
            QStringLiteral("revision-not-active"), true);
        if (!pending || pending.value().status !=
                            powercommscada::project::PublicationTaskStatus::PendingAuthorization
            || pending.value().rowVersion != 1
            || duplicateTask || duplicateTask.error().code
                != powercommscada::persistence::DbErrorCode::Conflict
            || !loadedTask || !loadedTask.value()
            || !(*loadedTask.value() == pending.value())
            || !currentSource
            || currentSource.value().artifact.modelJson
                != readOne.value()->modelJson
            || currentSource.value().revisionRowVersion
                != beforeSecondNode + 2
            || !createdFromStored
            || createdFromStored.value().publicationId
                != storedRequest.publicationId
            || staleStored || staleStored.error().code
                != powercommscada::persistence::DbErrorCode::Conflict
            || noActivation || noActivation.error().code
                != powercommscada::persistence::DbErrorCode::Conflict
            || wrongBaseline || wrongBaseline.error().code
                != powercommscada::persistence::DbErrorCode::Conflict) {
            qCritical() << "MySQL 待授权发布任务保存或读取失败"
                        << "create" << (pending ? QStringLiteral("ok") : pending.error().diagnosticCode)
                        << "duplicate" << (duplicateTask ? QStringLiteral("ok") : duplicateTask.error().diagnosticCode)
                        << "load" << (loadedTask ? QStringLiteral("ok") : loadedTask.error().diagnosticCode);
            return 1;
        }
        using PublicationStatus = powercommscada::project::PublicationTaskStatus;
        // These older lifecycle cases used to share one project and had no
        // persisted authorization. A current publication must have a real
        // session and an independent unresolved task must close its project.
        // Give each independent in-flight case its own project and current
        // same-project grant; no publication state is reset or forged.
        const QString fixtureConnection = QStringLiteral("probe-pub-fixture-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        QSqlDatabase fixtureDb = QSqlDatabase::addDatabase(QStringLiteral("QMYSQL"), fixtureConnection);
        const auto fixtureCleanup = qScopeGuard([&] { fixtureDb.close(); fixtureDb = {}; QSqlDatabase::removeDatabase(fixtureConnection); });
        fixtureDb.setHostName(config.host); fixtureDb.setPort(config.port);
        fixtureDb.setDatabaseName(config.databaseName); fixtureDb.setConnectOptions(config.connectOptions);
        if (!fixtureDb.open(config.username, qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_PASSWORD"))) {
            qCritical() << "MySQL 发布授权夹具连接失败"; return 1;
        }
        QSqlQuery fixtureSql(fixtureDb);
        const auto execFixture = [&](const QString &sql, const QVariantList &values = {}) {
            if (!fixtureSql.prepare(sql)) return false;
            for (const auto &value : values) fixtureSql.addBindValue(value);
            const bool ok = fixtureSql.exec(); fixtureSql.finish(); return ok;
        };
        powercommscada::identity::UserAccount scopeUser;
        scopeUser.userId = QStringLiteral("user-it"); scopeUser.username = QStringLiteral("probe-publication-user");
        scopeUser.normalizedUsername = scopeUser.username; scopeUser.displayName = QStringLiteral("发布测试用户");
        scopeUser.authzVersion = 1; scopeUser.createdAtUtc = scopeUser.updatedAtUtc = QDateTime::currentDateTimeUtc();
        const auto scopeSession = SessionTokenService{}.issue(scopeUser, scopeUser.createdAtUtc);
        if (!scopeSession
            || !execFixture("INSERT INTO iam_users VALUES('user-it','probe-publication-user','probe-publication-user','发布测试用户',1,0,1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))")
            || !execFixture("INSERT INTO iam_roles VALUES('probe-publication-role','发布测试角色',1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))")) {
            qCritical() << "MySQL 发布授权用户夹具创建失败"; return 1;
        }
        for (const auto &permission : {QStringLiteral("workspace.engineering.enter"), QStringLiteral("project.publish"), QStringLiteral("project.activate")})
            if (!execFixture("INSERT INTO iam_role_permissions VALUES('probe-publication-role',?,UTC_TIMESTAMP(6))", {permission})) {
                qCritical() << "MySQL 发布授权动作夹具创建失败"; return 1;
            }
        if (!execFixture("INSERT INTO iam_sessions(session_id,user_id,token_hash,authz_version_at_issue,created_at,last_activity_at,idle_expires_at,absolute_expires_at,row_version) VALUES(?,'user-it',?,1,?,?,?,?,1)",
                {scopeSession->record.sessionId, scopeSession->record.tokenHash, scopeSession->record.createdAtUtc,
                 scopeSession->record.lastActivityAtUtc, scopeSession->record.idleExpiresAtUtc, scopeSession->record.absoluteExpiresAtUtc})) {
            qCritical() << "MySQL 发布授权会话夹具创建失败"; return 1;
        }
        powercommscada::identity::CurrentSessionSuccess scopeSuccess;
        scopeSuccess.user = scopeUser; scopeSuccess.session = scopeSession->record; scopeSuccess.authorization.authzVersion = 1;
        powercommscada::identity::CurrentSessionResult scopeCurrent{
            powercommscada::identity::CurrentSessionOutcome::Success,
            powercommscada::identity::CurrentSessionDiagnostic::None,
            std::move(scopeSuccess), QDateTime::currentDateTimeUtc()};
        const auto grantProject = [&](const QString &id) {
            const QString binding = QStringLiteral("probe-grant-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
            return execFixture("INSERT INTO iam_project_users VALUES(?,'user-it')", {id})
                && execFixture("INSERT INTO iam_subject_role_scope_bindings(binding_id,subject_type,subject_id,role_id,project_id,scope_type,scope_id,enabled,row_version,created_at,updated_at,scope_match_policy) VALUES(?,'human_user','user-it','probe-publication-role',?,'project',?,1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),'exact_v1')", {binding,id,id});
        };
        if (!grantProject(projectId)) {qCritical() << "MySQL 发布工程授权夹具创建失败"; return 1;}
        struct PublicationFixture { QString projectId; QString revisionId; powercommscada::project::NodeRuntimeArtifact artifact; };
        const auto newPublicationFixture = [&](bool twoNodes) -> std::optional<PublicationFixture> {
            const QString suffix = QUuid::createUuid().toString(QUuid::WithoutBraces);
            Project fixtureProject; fixtureProject.projectId = QStringLiteral("pub-project-")+suffix;
            fixtureProject.name = QStringLiteral("发布隔离测试工程"); fixtureProject.status = ProjectStatus::PendingActivation;
            if (!repository->create(fixtureProject)) return {};
            powercommscada::project::ProjectRevision fixtureRevision;
            fixtureRevision.projectId=fixtureProject.projectId; fixtureRevision.revisionId=QStringLiteral("pub-revision-")+suffix;
            if (!revisions->createDraft(fixtureRevision,1,0) || !grantProject(fixtureProject.projectId)) return {};
            quint64 version=1; QString firstNode;
            for (int index=0;index<(twoNodes?2:1);++index) {
                auto channelCopy = index == 0 ? branchChannel : secondChannel;
                channelCopy.projectId=fixtureProject.projectId; channelCopy.revisionId=fixtureRevision.revisionId;
                channelCopy.channelId=QStringLiteral("pub-channel-%1-%2").arg(index).arg(suffix);
                channelCopy.nodeId=QStringLiteral("pub-node-%1").arg(index);
                if (!channels->createInDraft(channelCopy,version++)) return {};
                auto pointCopy = index == 0 ? branchPoint : secondPoint;
                pointCopy.projectId=fixtureProject.projectId; pointCopy.revisionId=fixtureRevision.revisionId;
                pointCopy.pointId=QStringLiteral("pub-point-%1-%2").arg(index).arg(suffix);
                pointCopy.iec104Inputs[0].channelId=channelCopy.channelId;
                pointCopy.iec104Inputs[0].bindingId=QStringLiteral("pub-binding-%1-%2").arg(index).arg(suffix);
                if (!points->createInDraft(pointCopy,version++)) return {};
                if (index==0) firstNode=channelCopy.nodeId;
            }
            const auto model=modelService.buildForNode(fixtureRevision.revisionId,version,firstNode);
            if (!model) return {};
            const auto artifact=artifacts->saveFromDraft(model.value(),0);
            if (!artifact) return {};
            return PublicationFixture{fixtureProject.projectId,fixtureRevision.revisionId,artifact.value()};
        };
        const QString lifecycleId = QStringLiteral("publication-lifecycle-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        const auto lifecycle = tasks->createPending(
            lifecycleId, *readOne.value(), QStringLiteral("user-it"), {}, true);
        const auto preparing = tasks->transition(lifecycleId,
            PublicationStatus::PendingAuthorization, PublicationStatus::Preparing, 1);
        const auto preparingSource = tasks->loadCurrentSource(
            lifecycleId, PublicationStatus::Preparing);
        const auto duplicatePreparing = tasks->transition(lifecycleId,
            PublicationStatus::PendingAuthorization, PublicationStatus::Preparing, 1);
        const auto prepared = tasks->transition(lifecycleId,
            PublicationStatus::Preparing, PublicationStatus::Prepared, 2);
        const auto lifecyclePreparedSource = tasks->loadCurrentSource(
            lifecycleId, PublicationStatus::Prepared);
        tasks->rememberScopeAuthorization(lifecycleId, scopeCurrent);
        const auto activating = tasks->transition(lifecycleId,
            PublicationStatus::Prepared, PublicationStatus::Activating, 3);
        const auto activatingSource = tasks->loadCurrentSource(
            lifecycleId, PublicationStatus::Activating);
        const auto unknown = tasks->transition(lifecycleId,
            PublicationStatus::Activating, PublicationStatus::ActualUnknown, 4);
        const auto retryUnknown = tasks->transition(lifecycleId,
            PublicationStatus::ActualUnknown, PublicationStatus::Preparing, 5);
        const auto multiFixture = newPublicationFixture(true);
        if (!multiFixture) {qCritical() << "MySQL 多节点发布隔离夹具准备失败"; return 1;}
        const QString multiNodeId = QStringLiteral("publication-multi-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        const auto multiPending = tasks->createPending(
            multiNodeId, multiFixture->artifact, QStringLiteral("user-it"), {}, true);
        const auto multiPreparing = tasks->transition(multiNodeId,
            PublicationStatus::PendingAuthorization, PublicationStatus::Preparing, 1);
        const auto multiPrepared = tasks->transition(multiNodeId,
            PublicationStatus::Preparing, PublicationStatus::Prepared, 2);
        tasks->rememberScopeAuthorization(multiNodeId, scopeCurrent);
        const auto multiActivating = tasks->transition(multiNodeId,
            PublicationStatus::Prepared, PublicationStatus::Activating, 3);
        const auto multiApplied = tasks->transition(multiNodeId,
            PublicationStatus::Activating,
            PublicationStatus::NodeAppliedPendingCommit, 4);
        const auto projectBeforeMultiCommit = repository->findById(multiFixture->projectId);
        if (!projectBeforeMultiCommit || !projectBeforeMultiCommit.value()) {
            qCritical() << "MySQL 无法读取多节点发布前工程";
            return 1;
        }
        const auto rejectedMultiCommit = tasks->commitAppliedSingleNode(
            multiNodeId, 5, projectBeforeMultiCommit.value()->rowVersion,
            multiFixture->revisionId);
        const auto projectAfterMultiCommit = repository->findById(multiFixture->projectId);
        if (!lifecycle || !preparing || preparing.value().rowVersion != 2
            || duplicatePreparing || duplicatePreparing.error().code
                != powercommscada::persistence::DbErrorCode::Conflict
            || !preparingSource || !prepared || !lifecyclePreparedSource
            || !activating || !activatingSource || !unknown
            || unknown.value().status != PublicationStatus::ActualUnknown
            || retryUnknown || retryUnknown.error().code
                != powercommscada::persistence::DbErrorCode::InvalidData
            || !multiPending || !multiPreparing || !multiPrepared
            || !multiActivating || !multiApplied || !projectBeforeMultiCommit
            || !projectBeforeMultiCommit.value() || rejectedMultiCommit
            || rejectedMultiCommit.error().code
                != powercommscada::persistence::DbErrorCode::Conflict
            || !projectAfterMultiCommit || !projectAfterMultiCommit.value()
            || !(*projectAfterMultiCommit.value()
                 == *projectBeforeMultiCommit.value())) {
            const auto detail=[](const auto &result){return result ? QStringLiteral("ok") : result.error().diagnosticCode;};
            qCritical() << "MySQL 发布任务状态转换或版本条件失败"
                        << "lifecycle" << detail(lifecycle) << "preparing" << detail(preparing)
                        << "prepared" << detail(prepared) << "activating" << detail(activating)
                        << "unknown" << detail(unknown) << "multiPending" << detail(multiPending)
                        << "multiPreparing" << detail(multiPreparing) << "multiPrepared" << detail(multiPrepared)
                        << "multiActivating" << detail(multiActivating) << "multiApplied" << detail(multiApplied);
            return 1;
        }
        const QString interruptedPrepareId = QStringLiteral("publication-interrupted-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        const auto interruptedFixture = newPublicationFixture(false);
        const auto preparedFixture = newPublicationFixture(false);
        const auto activatingFixture = newPublicationFixture(false);
        if (!interruptedFixture || !preparedFixture || !activatingFixture) {
            qCritical() << "MySQL 中断发布隔离夹具准备失败"; return 1;
        }
        const auto interruptedPending = tasks->createPending(
            interruptedPrepareId, interruptedFixture->artifact, QStringLiteral("user-it"), {}, true);
        const auto interruptedPreparing = tasks->transition(
            interruptedPrepareId, PublicationStatus::PendingAuthorization,
            PublicationStatus::Preparing, 1);
        const QString interruptedPreparedId = QStringLiteral("publication-prepared-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        const auto preparedPending = tasks->createPending(
            interruptedPreparedId, preparedFixture->artifact, QStringLiteral("user-it"), {}, true);
        const auto preparingForPrepared = tasks->transition(
            interruptedPreparedId, PublicationStatus::PendingAuthorization,
            PublicationStatus::Preparing, 1);
        const auto interruptedPrepared = tasks->transition(
            interruptedPreparedId, PublicationStatus::Preparing,
            PublicationStatus::Prepared, 2);
        const QString interruptedActivateId = QStringLiteral("publication-activating-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        const auto activatingPending = tasks->createPending(
            interruptedActivateId, activatingFixture->artifact, QStringLiteral("user-it"), {}, true);
        const auto preparingForActivate = tasks->transition(
            interruptedActivateId, PublicationStatus::PendingAuthorization,
            PublicationStatus::Preparing, 1);
        const auto preparedForActivate = tasks->transition(
            interruptedActivateId, PublicationStatus::Preparing,
            PublicationStatus::Prepared, 2);
        tasks->rememberScopeAuthorization(interruptedActivateId, scopeCurrent);
        const auto interruptedActivating = tasks->transition(
            interruptedActivateId, PublicationStatus::Prepared,
            PublicationStatus::Activating, 3);
        if (!interruptedPending || !interruptedPreparing
            || !preparedPending || !preparingForPrepared || !interruptedPrepared
            || !activatingPending || !preparingForActivate
            || !preparedForActivate || !interruptedActivating) {
            qCritical() << "MySQL 无法建立中断发布任务测试数据";
            return 1;
        }
        powercommscada::project::BoundedPublicationPreparationWorker publicationWorker(
            [config](QString *factoryError)
                -> std::unique_ptr<powercommscada::project::IPublicationTaskRepository> {
                auto connected = MySqlPublicationTaskRepository::connect(
                    config, qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_PASSWORD"));
                if (!connected) {
                    if (factoryError) *factoryError = connected.error().diagnosticCode;
                    return nullptr;
                }
                return connected.takeValue();
            });
        QString publicationWorkerError;
        if (!publicationWorker.start(&publicationWorkerError)) {
            qCritical() << "MySQL 发布准备工作线程启动失败" << publicationWorkerError;
            return 1;
        }
        const auto recovery = publicationWorker.recoverySummary();
        const auto recoveredPrepare = tasks->find(interruptedPrepareId);
        const auto recoveredPrepared = tasks->find(interruptedPreparedId);
        const auto recoveredActivating = tasks->find(interruptedActivateId);
        const auto recoveredApplied = tasks->find(multiNodeId);
        const auto untouchedPending = tasks->find(taskId);
        if (recovery.failedBeforeActivation < 2
            || recovery.actualUnknownAfterActivation < 2
            || !recoveredPrepare || !recoveredPrepare.value()
            || recoveredPrepare.value()->status != PublicationStatus::Failed
            || recoveredPrepare.value()->rowVersion != 3
            || !recoveredPrepared || !recoveredPrepared.value()
            || recoveredPrepared.value()->status != PublicationStatus::Failed
            || recoveredPrepared.value()->rowVersion != 4
            || !recoveredActivating || !recoveredActivating.value()
            || recoveredActivating.value()->status != PublicationStatus::ActualUnknown
            || recoveredActivating.value()->rowVersion != 5
            || !recoveredApplied || !recoveredApplied.value()
            || recoveredApplied.value()->status != PublicationStatus::ActualUnknown
            || recoveredApplied.value()->rowVersion != 6
            || !untouchedPending || !untouchedPending.value()
            || untouchedPending.value()->status != PublicationStatus::PendingAuthorization) {
            qCritical() << "MySQL 中断发布任务恢复状态不正确";
            return 1;
        }
        powercommscada::identity::UserAccount publicationUser;
        publicationUser.userId = QStringLiteral("user-it");
        publicationUser.username = QStringLiteral("publication-operator");
        publicationUser.normalizedUsername = publicationUser.username;
        publicationUser.displayName = QStringLiteral("Publication Operator");
        publicationUser.authzVersion = 1;
        const QDateTime publicationNow = QDateTime::currentDateTimeUtc();
        const auto publicationSession = SessionTokenService{}.issue(
            publicationUser, publicationNow);
        if (!publicationSession) {
            qCritical() << "发布准备测试会话创建失败";
            return 1;
        }
        powercommscada::identity::CurrentSessionSuccess publicationCurrent;
        publicationCurrent.user = publicationUser;
        publicationCurrent.session = publicationSession->record;
        publicationCurrent.authorization.authzVersion = 1;
        powercommscada::identity::RoleBinding publishBinding;
        publishBinding.subjectId = publicationUser.userId;
        publishBinding.roleId = QStringLiteral("publisher-it");
        publishBinding.projectId = projectId;
        publishBinding.scopeType = ScopeType::Project;
        publishBinding.scopeId = projectId;
        publishBinding.permissions = {QStringLiteral("project.publish"),
                                      QStringLiteral("project.activate")};
        publicationCurrent.authorization.bindings.append(publishBinding);
        powercommscada::identity::CurrentSessionResult publicationIdentityResult{
            powercommscada::identity::CurrentSessionOutcome::Success,
            powercommscada::identity::CurrentSessionDiagnostic::None,
            std::move(publicationCurrent), publicationNow};
        powercommscada::integration::forward_::ForwardWelcome publicationWelcome;
        publicationWelcome.nodeId = branchChannel.nodeId;
        publicationWelcome.instanceId = QStringLiteral("instance-it");
        publicationWelcome.sessionEpoch = 1;
        publicationWelcome.maxBatchBytes = 4096;
        publicationWelcome.expectedConfigRevisions.insert(projectId, QString{});
        auto publicationPreparation = publicationWorker.submit(
            taskId, std::move(publicationIdentityResult), publicationWelcome,
            {QStringLiteral("configFirstApply")});
        if (!publicationPreparation.accepted()) {
            qCritical() << "MySQL 发布准备工作线程未接纳任务";
            return 1;
        }
        publicationPreparation.result.waitForFinished();
        const auto preparedSource = publicationPreparation.result.result();
        if (!preparedSource
            || preparedSource.value().publication.projectModelJson
                != readOne.value()->modelJson
            || !publicationWorker.stop(&publicationWorkerError)) {
            qCritical() << "MySQL 发布准备工作线程未读取当前工件";
            return 1;
        }
        const auto changedAfterArtifact = revisions->updateDraftNote(
            inheritedDraft.revisionId, beforeSecondNode + 2,
            QStringLiteral("节点工件生成后草稿变化"));
        const auto rejectedStaleArtifact = artifacts->saveFromDraft(
            nodeOneModel.value(), 2);
        if (!changedAfterArtifact
            || readOne.value()->currentFor(changedAfterArtifact.value().rowVersion)
            || rejectedStaleArtifact || rejectedStaleArtifact.error().code
                != powercommscada::persistence::DbErrorCode::Conflict) {
            qCritical() << "MySQL 节点工件未按草稿版本失效";
            return 1;
        }
        const auto staleTask = tasks->createPending(
            QStringLiteral("publication-stale-%1")
                .arg(QUuid::createUuid().toString(QUuid::WithoutBraces)),
            *readOne.value(), QStringLiteral("user-it"), {}, false);
        const auto staleSource = tasks->loadCurrentSource(taskId);
        const auto expired = tasks->expire(taskId, 1);
        const auto staleExpire = tasks->expire(taskId, 1);
        if (staleTask || staleTask.error().code
                != powercommscada::persistence::DbErrorCode::Conflict
            || staleSource || staleSource.error().code
                != powercommscada::persistence::DbErrorCode::Conflict
            || !expired || expired.value().status
                != powercommscada::project::PublicationTaskStatus::Expired
            || expired.value().rowVersion != 2
            || staleExpire || staleExpire.error().code
                != powercommscada::persistence::DbErrorCode::Conflict) {
            qCritical() << "MySQL 发布任务来源或过期版本边界失败";
            return 1;
        }

        // A separate one-node draft verifies the three-row commit without
        // changing the multi-node draft used above.
        Project soloProject;
        soloProject.projectId = QStringLiteral("solo-it-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        soloProject.name = QStringLiteral("单节点发布测试工程");
        soloProject.status = ProjectStatus::PendingActivation;
        const auto soloCreated = repository->create(soloProject);
        powercommscada::project::ProjectRevision soloDraft;
        soloDraft.revisionId = QStringLiteral("solo-revision-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        soloDraft.projectId = soloProject.projectId;
        soloDraft.changeNote = QStringLiteral("单节点发布草稿");
        const auto soloRevision = revisions->createDraft(soloDraft, 1, 0);
        auto soloChannel = branchChannel;
        soloChannel.projectId = soloProject.projectId;
        soloChannel.revisionId = soloDraft.revisionId;
        soloChannel.channelId = QStringLiteral("solo-channel-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        soloChannel.nodeId = QStringLiteral("solo-node");
        const auto soloChannelCreated = channels->createInDraft(soloChannel, 1);
        auto soloPoint = branchPoint;
        soloPoint.projectId = soloProject.projectId;
        soloPoint.revisionId = soloDraft.revisionId;
        soloPoint.pointId = QStringLiteral("solo-point-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        soloPoint.iec104Inputs[0].channelId = soloChannel.channelId;
        soloPoint.iec104Inputs[0].bindingId = QStringLiteral("solo-binding-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        const auto soloPointCreated = points->createInDraft(soloPoint, 2);
        const auto soloModel = modelService.buildForNode(
            soloDraft.revisionId, 3, soloChannel.nodeId);
        if (!soloCreated || !soloRevision || !soloChannelCreated
            || !soloPointCreated || !soloModel) {
            qCritical() << "MySQL 单节点发布来源准备失败"
                        << (soloModel ? QStringLiteral("ok")
                                      : soloModel.error().diagnosticCode);
            return 1;
        }
        if (!grantProject(soloProject.projectId)) {
            qCritical() << "MySQL 单节点工程授权夹具创建失败"; return 1;
        }
        const auto soloArtifact = artifacts->saveFromDraft(soloModel.value(), 0);
        if (!soloArtifact) {
            qCritical() << "MySQL 单节点工件保存失败"
                        << soloArtifact.error().diagnosticCode;
            return 1;
        }
        const QString soloTaskId = QStringLiteral("solo-publication-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        const auto soloActivationSource = tasks->publicationSource(
            soloProject.projectId, soloDraft.revisionId, soloChannel.nodeId);
        if (!soloActivationSource
            || !soloActivationSource.value().activationRequired
            || !soloActivationSource.value().expectedActualRevision.isEmpty()
            || soloActivationSource.value().sourceRowVersion
                != soloArtifact.value().sourceRowVersion
            || soloActivationSource.value().artifactRowVersion
                != soloArtifact.value().rowVersion) {
            qCritical() << "MySQL 首次激活来源提示失败";
            return 1;
        }
        const auto soloPending = tasks->createPending(soloTaskId,
            soloArtifact.value(), QStringLiteral("user-it"), {}, true);
        const auto soloPreparing = tasks->transition(soloTaskId,
            PublicationStatus::PendingAuthorization, PublicationStatus::Preparing, 1);
        const auto soloPrepared = tasks->transition(soloTaskId,
            PublicationStatus::Preparing, PublicationStatus::Prepared, 2);
        tasks->rememberScopeAuthorization(soloTaskId, scopeCurrent);
        const auto soloActivating = tasks->transition(soloTaskId,
            PublicationStatus::Prepared, PublicationStatus::Activating, 3);
        const auto soloApplied = tasks->transition(soloTaskId,
            PublicationStatus::Activating,
            PublicationStatus::NodeAppliedPendingCommit, 4);
        const auto wrongRevision = tasks->commitAppliedSingleNode(
            soloTaskId, 5, 2, inheritedDraft.revisionId);
        const auto staleProject = tasks->commitAppliedSingleNode(
            soloTaskId, 5, 1, soloDraft.revisionId);
        const auto soloBeforeCommit = repository->findById(soloProject.projectId);
        const auto soloCommitted = tasks->commitAppliedSingleNode(
            soloTaskId, 5, 2, soloDraft.revisionId);
        const auto soloAfterCommit = repository->findById(soloProject.projectId);
        const auto soloRevisionAfterCommit = revisions->findById(soloDraft.revisionId);
        const auto duplicateSoloCommit = tasks->commitAppliedSingleNode(
            soloTaskId, 5, 2, soloDraft.revisionId);
        if (!soloArtifact || !soloPending || !soloPreparing || !soloPrepared
            || !soloActivating || !soloApplied || wrongRevision || staleProject
            || wrongRevision.error().code
                != powercommscada::persistence::DbErrorCode::Conflict
            || staleProject.error().code
                != powercommscada::persistence::DbErrorCode::Conflict
            || !soloBeforeCommit || !soloBeforeCommit.value()
            || soloBeforeCommit.value()->status != ProjectStatus::PendingActivation
            || !soloBeforeCommit.value()->activeRevisionId.isEmpty()
            || !soloCommitted || soloCommitted.value().status != PublicationStatus::Completed
            || soloCommitted.value().rowVersion != 6
            || !soloAfterCommit || !soloAfterCommit.value()
            || soloAfterCommit.value()->status != ProjectStatus::Active
            || soloAfterCommit.value()->activeRevisionId != soloDraft.revisionId
            || soloAfterCommit.value()->rowVersion != 3
            || !soloRevisionAfterCommit || !soloRevisionAfterCommit.value()
            || soloRevisionAfterCommit.value()->status
                != powercommscada::project::ProjectRevisionStatus::Published
            || duplicateSoloCommit || duplicateSoloCommit.error().code
                != powercommscada::persistence::DbErrorCode::Conflict) {
            qCritical() << "MySQL 单节点发布原子确认或并发保护失败"
                        << (soloCommitted ? QStringLiteral("committed")
                                          : soloCommitted.error().diagnosticCode);
            return 1;
        }
        const auto activeRevisions = tasks->activeRevisions({
            soloProject.projectId, projectId, QStringLiteral("missing-project-it")});
        if (!activeRevisions || activeRevisions.value().size() != 1
            || activeRevisions.value().value(soloProject.projectId)
                != soloDraft.revisionId) {
            qCritical() << "MySQL 启动生效版本快照未区分已发布与未发布工程";
            return 1;
        }
        // A separate real-time bundle uses the same authenticated task and
        // scope-installation path, while keeping its bytes out of legacy JSON.
        Project bundleProject;bundleProject.projectId=QStringLiteral("bundle-probe-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        bundleProject.name=QStringLiteral("分块发布测试工程");bundleProject.status=ProjectStatus::PendingActivation;
        powercommscada::project::ProjectRevision bundleDraft;bundleDraft.projectId=bundleProject.projectId;bundleDraft.revisionId=QStringLiteral("bundle-revision-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        auto bundleChannel=soloChannel;bundleChannel.projectId=bundleProject.projectId;bundleChannel.revisionId=bundleDraft.revisionId;
        auto bundlePoint=soloPoint;bundlePoint.projectId=bundleProject.projectId;bundlePoint.revisionId=bundleDraft.revisionId;bundlePoint.historyPolicy.reset();
        const auto bundleProjectSaved=repository->create(bundleProject);const auto bundleDraftSaved=revisions->createDraft(bundleDraft,1,0);
        const auto bundleChannelSaved=channels->createInDraft(bundleChannel,1);const auto bundlePointSaved=points->createInDraft(bundlePoint,2);
        if(!bundleProjectSaved||!bundleDraftSaved||!bundleChannelSaved||!bundlePointSaved||!grantProject(bundleProject.projectId)){
            qCritical()<<"分块发布事务夹具准备失败";return 1;}
        const auto bundleArtifact=revisions->prepareRuntimeBundle(bundleDraft.revisionId,3,bundleChannel.nodeId,0);
        if(!bundleArtifact){qCritical()<<"分块发布工件生成失败"<<bundleArtifact.error().diagnosticCode;return 1;}
        powercommscada::project::PublicationTaskCreationRequest bundleRequest;
        bundleRequest.publicationId=QStringLiteral("bundle-task-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        bundleRequest.projectId=bundleProject.projectId;bundleRequest.revisionId=bundleDraft.revisionId;bundleRequest.nodeId=bundleChannel.nodeId;
        bundleRequest.sourceRowVersion=3;bundleRequest.artifactRowVersion=1;bundleRequest.activationRequired=true;
        const auto bundlePending=tasks->createPendingFromStored(bundleRequest,u"user-it");
        const auto bundleSource=tasks->loadCurrentSource(bundleRequest.publicationId);
        const auto bundlePreparing=tasks->transition(bundleRequest.publicationId,PublicationStatus::PendingAuthorization,PublicationStatus::Preparing,1);
        const auto bundlePrepared=tasks->transition(bundleRequest.publicationId,PublicationStatus::Preparing,PublicationStatus::Prepared,2);
        tasks->rememberScopeAuthorization(bundleRequest.publicationId,scopeCurrent);
        const auto bundleActivating=tasks->transition(bundleRequest.publicationId,PublicationStatus::Prepared,PublicationStatus::Activating,3);
        const auto bundleApplied=tasks->transition(bundleRequest.publicationId,PublicationStatus::Activating,PublicationStatus::NodeAppliedPendingCommit,4);
        const auto bundleWrongRevision=tasks->commitAppliedSingleNode(bundleRequest.publicationId,5,2,soloDraft.revisionId);
        const auto bundleStale=tasks->commitAppliedSingleNode(bundleRequest.publicationId,5,1,bundleDraft.revisionId);
        const auto bundleCommitted=tasks->commitAppliedSingleNode(bundleRequest.publicationId,5,2,bundleDraft.revisionId);
        const auto bundleDuplicate=tasks->commitAppliedSingleNode(bundleRequest.publicationId,5,2,bundleDraft.revisionId);
        if(!bundlePending||bundlePending.value().artifactFormat!=QStringLiteral("bundle_v1")||!bundleSource||!bundleSource.value().runtimeBundle
            ||!bundlePreparing||!bundlePrepared||!bundleActivating||!bundleApplied||bundleWrongRevision||bundleStale||!bundleCommitted
            ||bundleCommitted.value().status!=PublicationStatus::Completed||bundleDuplicate){
            qCritical()<<"分块发布 SQL 提交或 CAS 失败"<<(bundleCommitted?QStringLiteral("committed"):bundleCommitted.error().diagnosticCode);return 1;}
        qInfo()<<"Bundle publication repository: source binding, scope authorization, CAS commit and duplicate rejection passed";
        // A targeted repository run stops here; the complete probe continues
        // through its unrelated identity and service scenarios by default.
        if(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_BUNDLE_PUBLICATION_ONLY")==1)return 0;
        powercommscada::project::ProjectRevision nextSoloDraft;
        nextSoloDraft.revisionId = QStringLiteral("solo-next-revision-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        nextSoloDraft.projectId = soloProject.projectId;
        nextSoloDraft.basedOnRevisionId = soloDraft.revisionId;
        nextSoloDraft.changeNote = QStringLiteral("已启用工程后续发布草稿");
        const auto nextSoloRevision = revisions->createDraft(
            nextSoloDraft, soloAfterCommit.value()->rowVersion,
            soloRevisionAfterCommit.value()->rowVersion);
        if (!nextSoloRevision) {
            qCritical() << "MySQL 已启用工程后续草稿创建失败"
                        << nextSoloRevision.error().diagnosticCode;
            return 1;
        }
        const auto nextSoloModel = modelService.buildForNode(
            nextSoloDraft.revisionId, nextSoloRevision.value().rowVersion,
            soloChannel.nodeId);
        if (!nextSoloModel) {
            qCritical() << "MySQL 已启用工程后续节点模型生成失败"
                        << nextSoloModel.error().diagnosticCode;
            return 1;
        }
        const auto nextSoloArtifact = artifacts->saveFromDraft(nextSoloModel.value(), 0);
        if (!nextSoloArtifact) {
            qCritical() << "MySQL 已启用工程后续节点工件保存失败"
                        << nextSoloArtifact.error().diagnosticCode;
            return 1;
        }
        powercommscada::project::PublicationTaskCreationRequest nextSoloRequest;
        nextSoloRequest.publicationId = QStringLiteral("solo-next-publication-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        nextSoloRequest.projectId = soloProject.projectId;
        nextSoloRequest.revisionId = nextSoloDraft.revisionId;
        nextSoloRequest.nodeId = soloChannel.nodeId;
        nextSoloRequest.sourceRowVersion = nextSoloArtifact.value().sourceRowVersion;
        nextSoloRequest.artifactRowVersion = nextSoloArtifact.value().rowVersion;
        nextSoloRequest.expectedActualRevision = soloDraft.revisionId;
        const auto visibleSource = tasks->publicationSource(
            soloProject.projectId, nextSoloDraft.revisionId, soloChannel.nodeId);
        const auto missingSource = tasks->publicationSource(
            soloProject.projectId, nextSoloDraft.revisionId, u"unknown-node");
        if (!visibleSource
            || visibleSource.value().sourceRowVersion != nextSoloRequest.sourceRowVersion
            || visibleSource.value().artifactRowVersion != nextSoloRequest.artifactRowVersion
            || visibleSource.value().expectedActualRevision != soloDraft.revisionId
            || visibleSource.value().activationRequired
            || missingSource
            || missingSource.error().code
                != powercommscada::persistence::DbErrorCode::NotFound) {
            qCritical() << "MySQL 发布来源版本提示失败";
            return 1;
        }
        const auto nextSoloPending = tasks->createPendingFromStored(
            nextSoloRequest, QStringLiteral("user-it"));
        nextSoloRequest.publicationId = QStringLiteral("solo-wrong-base-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        nextSoloRequest.expectedActualRevision.clear();
        const auto nextSoloWrongBaseline = tasks->createPendingFromStored(
            nextSoloRequest, QStringLiteral("user-it"));
        if (!nextSoloPending
            || nextSoloPending.value().status != PublicationStatus::PendingAuthorization
            || nextSoloPending.value().activationRequired
            || nextSoloPending.value().expectedActualRevision != soloDraft.revisionId
            || nextSoloWrongBaseline
            || nextSoloWrongBaseline.error().code
                != powercommscada::persistence::DbErrorCode::Conflict) {
            qCritical() << "MySQL 已启用工程普通发布任务或生效基线校验失败";
            return 1;
        }
        // Resolve unknown only from a matching durable node observation.
        const auto toUnknown = [&](const QString &id) {
            tasks->rememberScopeAuthorization(id, scopeCurrent);
            return tasks->transition(id, PublicationStatus::PendingAuthorization, PublicationStatus::Preparing, 1)
                && tasks->transition(id, PublicationStatus::Preparing, PublicationStatus::Prepared, 2)
                && tasks->transition(id, PublicationStatus::Prepared, PublicationStatus::Activating, 3)
                && tasks->transition(id, PublicationStatus::Activating, PublicationStatus::ActualUnknown, 4);
        };
        const auto beforeReconcile = repository->findById(soloProject.projectId);
        if (!beforeReconcile || !beforeReconcile.value() || !toUnknown(nextSoloPending.value().publicationId)) return 1;
        const auto currentProjectVersion = beforeReconcile.value()->rowVersion;
        const QByteArray invalidHash(64, '0');
        const auto wrongProof = tasks->reconcileObservedSingleNode(nextSoloPending.value().publicationId,
            5, currentProjectVersion, soloDraft.revisionId, soloTaskId, invalidHash);
        const auto staleProof = tasks->reconcileObservedSingleNode(nextSoloPending.value().publicationId,
            4, currentProjectVersion, soloDraft.revisionId, soloTaskId, soloArtifact.value().modelSha256);
        const auto restoredOld = tasks->reconcileObservedSingleNode(nextSoloPending.value().publicationId,
            5, currentProjectVersion, soloDraft.revisionId, soloTaskId, soloArtifact.value().modelSha256);
        if (wrongProof || staleProof || !restoredOld || restoredOld.value().status != PublicationStatus::Failed) {
            qCritical() << "MySQL unknown baseline reconciliation rejected/accepted wrong proof"; return 1;
        }
        const QString recoveryTaskId = QStringLiteral("recovery-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        const auto recoveryTask = tasks->createPending(recoveryTaskId, nextSoloArtifact.value(),
            QStringLiteral("user-it"), soloDraft.revisionId, false);
        if (!recoveryTask || !toUnknown(recoveryTaskId)) return 1;
        const auto wrongPublication = tasks->reconcileObservedSingleNode(recoveryTaskId,
            5, currentProjectVersion, nextSoloDraft.revisionId, soloTaskId, nextSoloArtifact.value().modelSha256);
        const auto recovered = tasks->reconcileObservedSingleNode(recoveryTaskId,
            5, currentProjectVersion, nextSoloDraft.revisionId, recoveryTaskId, nextSoloArtifact.value().modelSha256);
        const auto repeated = tasks->reconcileObservedSingleNode(recoveryTaskId,
            5, currentProjectVersion, nextSoloDraft.revisionId, recoveryTaskId, nextSoloArtifact.value().modelSha256);
        const auto activeAfterRecovery = repository->findById(soloProject.projectId);
        if (wrongPublication || !recovered || recovered.value().status != PublicationStatus::Completed || repeated
            || !activeAfterRecovery || !activeAfterRecovery.value()
            || activeAfterRecovery.value()->activeRevisionId != nextSoloDraft.revisionId) {
            qCritical() << "MySQL unknown target reconciliation did not commit exactly once"
                << (recovered ? QStringLiteral("ok") : recovered.error().diagnosticCode); return 1;
        }
        Project corruptProject;
        corruptProject.projectId = QStringLiteral("corrupt-it-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        corruptProject.name = QStringLiteral("损坏版本引用测试工程");
        corruptProject.status = ProjectStatus::Active;
        corruptProject.activeRevisionId = QStringLiteral("missing-revision-it");
        const auto corruptCreated = repository->create(corruptProject);
        const auto corruptSnapshot = tasks->activeRevisions({corruptProject.projectId});
        if (!corruptCreated || corruptSnapshot
            || corruptSnapshot.error().diagnosticCode
                != QStringLiteral("PUBLICATION_ACTIVE_REVISIONS_RECORD_INVALID")) {
            qCritical() << "MySQL 启动快照未拒绝悬空活动修订";
            return 1;
        }
        Project wrongOwner = corruptProject;
        wrongOwner.projectId = QStringLiteral("wrong-owner-it-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        wrongOwner.activeRevisionId = soloDraft.revisionId;
        const auto wrongOwnerCreated = repository->create(wrongOwner);
        const auto wrongOwnerSnapshot = tasks->activeRevisions({wrongOwner.projectId});
        if (!wrongOwnerCreated || wrongOwnerSnapshot
            || wrongOwnerSnapshot.error().diagnosticCode
                != QStringLiteral("PUBLICATION_ACTIVE_REVISIONS_RECORD_INVALID")) {
            qCritical() << "MySQL 启动快照未拒绝跨工程活动修订";
            return 1;
        }
#else
        if (nodeOneModel || nodeTwoModel
            || !revisionAfterNodeModels || !revisionAfterNodeModels.value()
            || revisionAfterNodeModels.value()->rowVersion != beforeSecondNode + 2
            || nodeOneModel.error().diagnosticCode
                   != QStringLiteral("FRAMEWORK_APP_BUILDER_UNAVAILABLE")
            || nodeTwoModel.error().diagnosticCode
                   != QStringLiteral("FRAMEWORK_APP_BUILDER_UNAVAILABLE")) {
            qCritical() << "未链接 Framework/app 时节点模型生成未关闭";
            return 1;
        }
#endif

        auto identityRepositoryResult = MySqlIdentityRepository::connect(
            config, qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_PASSWORD"));
        if (!identityRepositoryResult) {
            qCritical().noquote()
                << identityRepositoryResult.error().userMessage
                << "(" << identityRepositoryResult.error().diagnosticCode << ")";
            return 1;
        }
        std::unique_ptr<MySqlIdentityRepository> identityRepository =
            identityRepositoryResult.takeValue();
        const QString identitySuffix =
            QUuid::createUuid().toString(QUuid::WithoutBraces).left(12);
        LoginIdentityRecord identity;
        identity.user.userId = QStringLiteral("identity-it-%1").arg(identitySuffix);
        identity.user.username = QStringLiteral("ＥＰＡＣＳ-%1").arg(identitySuffix);
        identity.user.normalizedUsername = normalizeUsername(identity.user.username);
        identity.user.displayName = QStringLiteral("集成测试管理员");
        identity.password.algorithm = PasswordHasher::algorithmId();
        identity.password.formatVersion = PasswordHasher::formatVersion();
        identity.password.iterations = 600000;
        identity.password.salt = QByteArray(16, 's');
        identity.password.derivedKey = QByteArray(32, 'h');
        identity.password.pepperRef = QStringLiteral("identity.password.pepper.v1");

        const auto createdIdentity = identityRepository->create(identity);
        if (!createdIdentity || createdIdentity.value().user.rowVersion != 1
            || !createdIdentity.value().user.createdAtUtc.isValid()) {
            qCritical() << "MySQL Identity Repository 原子创建/时间语义验证失败";
            return 1;
        }
        const auto loginLookup = identityRepository->findForLogin(
            QStringLiteral(" epacs-%1 ").arg(identitySuffix.toUpper()));
        if (!loginLookup || !loginLookup.value().has_value()
            || loginLookup.value()->user.userId != identity.user.userId
            || loginLookup.value()->password.derivedKey != identity.password.derivedKey) {
            qCritical() << "MySQL Identity Repository 用户名规范化查询失败";
            return 1;
        }

        LoginIdentityRecord conflicting = identity;
        conflicting.user.userId =
            QStringLiteral("identity-conflict-%1").arg(identitySuffix);
        conflicting.user.username =
            QStringLiteral("epacs-%1").arg(identitySuffix.toUpper());
        conflicting.user.normalizedUsername = normalizeUsername(conflicting.user.username);
        const auto duplicateIdentity = identityRepository->create(conflicting);
        if (duplicateIdentity
            || duplicateIdentity.error().code
                   != powercommscada::persistence::DbErrorCode::Conflict) {
            qCritical() << "MySQL Identity Repository 未拒绝规范化后的重复用户名";
            return 1;
        }
        const auto rolledBack = identityRepository->findById(conflicting.user.userId);
        if (!rolledBack || rolledBack.value().has_value()) {
            qCritical() << "MySQL Identity Repository 冲突事务留下了孤立用户";
            return 1;
        }

        auto authorizationRepositoryResult = MySqlAuthorizationRepository::connect(
            config, qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_PASSWORD"));
        if (!authorizationRepositoryResult) {
            qCritical().noquote()
                << authorizationRepositoryResult.error().userMessage
                << "(" << authorizationRepositoryResult.error().diagnosticCode << ")";
            return 1;
        }
        std::unique_ptr<MySqlAuthorizationRepository> authorizationRepository =
            authorizationRepositoryResult.takeValue();

        RoleDefinition controllerRole;
        controllerRole.roleId = QStringLiteral("role-controller-%1").arg(identitySuffix);
        controllerRole.name = QStringLiteral("集成测试控制角色");
        controllerRole.permissions = {QStringLiteral("control.request")};
        const auto createdControllerRole =
            authorizationRepository->createRole(controllerRole);
        if (!createdControllerRole
            || createdControllerRole.value().permissions != controllerRole.permissions) {
            qCritical() << "MySQL Authorization Repository 创建角色/权限失败";
            return 1;
        }

        RoleDefinition viewerRole;
        viewerRole.roleId = QStringLiteral("role-viewer-%1").arg(identitySuffix);
        viewerRole.name = QStringLiteral("集成测试查看角色");
        viewerRole.permissions = {QStringLiteral("point.read")};
        if (!authorizationRepository->createRole(viewerRole)) {
            qCritical() << "MySQL Authorization Repository 创建第二角色失败";
            return 1;
        }

        SubjectRoleScopeBinding stationA;
        stationA.bindingId = QStringLiteral("binding-a-%1").arg(identitySuffix);
        stationA.subjectType = SubjectType::HumanUser;
        stationA.subjectId = identity.user.userId;
        stationA.roleId = controllerRole.roleId;
        stationA.projectId = projectId;
        stationA.scopeType = ScopeType::Station;
        stationA.scopeId = QStringLiteral("station-a");
        if (!authorizationRepository->createBinding(stationA)) {
            qCritical() << "MySQL Authorization Repository 创建站 A 绑定失败";
            return 1;
        }

        SubjectRoleScopeBinding stationB = stationA;
        stationB.bindingId = QStringLiteral("binding-b-%1").arg(identitySuffix);
        stationB.roleId = viewerRole.roleId;
        stationB.scopeId = QStringLiteral("station-b");
        if (!authorizationRepository->createBinding(stationB)) {
            qCritical() << "MySQL Authorization Repository 创建站 B 绑定失败";
            return 1;
        }

        const auto authorization =
            authorizationRepository->loadForHumanUser(identity.user.userId);
        if (!authorization || authorization.value().authzVersion != 3
            || authorization.value().bindings.size() != 2) {
            qCritical() << "MySQL Authorization Repository authzVersion/绑定读取失败";
            return 1;
        }
        ResourceContext stationAResource;
        stationAResource.projectId = projectId;
        stationAResource.scopeIds.insert(ScopeType::Station,
                                         QStringLiteral("station-a"));
        ResourceContext stationBResource;
        stationBResource.projectId = projectId;
        stationBResource.scopeIds.insert(ScopeType::Station,
                                         QStringLiteral("station-b"));
        AuthorizationEvaluator evaluator;
        const QDateTime nowUtc = QDateTime::currentDateTimeUtc();
        if (!evaluator.allows(identity.user.userId,
                              authorization.value().bindings,
                              QStringLiteral("control.request"),
                              stationAResource, nowUtc)
            || evaluator.allows(identity.user.userId,
                                authorization.value().bindings,
                                QStringLiteral("control.request"),
                                stationBResource, nowUtc)) {
            qCritical() << "MySQL 授权投影破坏了同一绑定动作与范围语义";
            return 1;
        }

        SubjectRoleScopeBinding unsupportedSystem = stationA;
        unsupportedSystem.bindingId =
            QStringLiteral("binding-system-%1").arg(identitySuffix);
        unsupportedSystem.subjectType = SubjectType::System;
        unsupportedSystem.subjectId = QStringLiteral("system-001");
        const auto systemResult =
            authorizationRepository->createBinding(unsupportedSystem);
        if (systemResult
            || systemResult.error().diagnosticCode
                   != QStringLiteral("SYSTEM_SUBJECT_NOT_IMPLEMENTED")) {
            qCritical() << "系统主体未交付时仍可创建授权绑定";
            return 1;
        }

        const auto refreshedIdentity =
            identityRepository->findById(identity.user.userId);
        if (!refreshedIdentity || !refreshedIdentity.value().has_value()
            || refreshedIdentity.value()->user.authzVersion
                   != authorization.value().authzVersion) {
            qCritical() << "会话签发前未读取到最新 authzVersion";
            return 1;
        }
        const SessionTokenService sessionService;
        const QDateTime issuedAtUtc = QDateTime::currentDateTimeUtc();
        const auto issued = sessionService.issue(
            refreshedIdentity.value()->user, issuedAtUtc);
        if (!issued || issued->rawToken.size() != 43
            || issued->record.tokenHash.size() != 32) {
            qCritical() << "会话令牌签发失败";
            return 1;
        }

        auto sessionRepositoryResult = MySqlSessionRepository::connect(
            config, qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_PASSWORD"));
        if (!sessionRepositoryResult) {
            qCritical().noquote()
                << sessionRepositoryResult.error().userMessage
                << "(" << sessionRepositoryResult.error().diagnosticCode << ")";
            return 1;
        }
        std::unique_ptr<MySqlSessionRepository> sessionRepository =
            sessionRepositoryResult.takeValue();
        const auto createdSession = sessionRepository->create(issued->record);
        if (!createdSession || createdSession.value().rowVersion != 1
            || createdSession.value().tokenHash != issued->record.tokenHash) {
            qCritical() << "MySQL Session Repository 创建会话失败";
            return 1;
        }
        const auto sessionLookup =
            sessionRepository->findByTokenHash(issued->record.tokenHash);
        if (!sessionLookup || !sessionLookup.value().has_value()
            || sessionLookup.value()->sessionId != issued->record.sessionId) {
            qCritical() << "MySQL Session Repository 摘要查询失败";
            return 1;
        }

        const QDateTime activityAtUtc = issuedAtUtc.addSecs(60);
        const QDateTime renewedIdleUtc = sessionService.nextIdleExpiry(
            sessionLookup.value().value(), activityAtUtc);
        const auto renewed = sessionRepository->recordActivity(
            issued->record.sessionId, 1, activityAtUtc, renewedIdleUtc);
        if (!renewed || renewed.value().rowVersion != 2
            || renewed.value().lastActivityAtUtc != activityAtUtc
            || renewed.value().idleExpiresAtUtc != renewedIdleUtc) {
            qCritical() << "MySQL Session Repository 活动续期失败";
            return 1;
        }
        // Pre-release policy promotes a still-valid legacy session atomically,
        // while the repository must not revive an already expired one.
        auto legacy = sessionService.issue(refreshedIdentity.value()->user, issuedAtUtc.addSecs(-60));
        if (!legacy) return 1;
        legacy->record.idleExpiresAtUtc = issuedAtUtc.addSecs(30);
        legacy->record.absoluteExpiresAtUtc = issuedAtUtc.addSecs(60);
        if (!sessionRepository->create(legacy->record)) return 1;
        const auto promoted = sessionRepository->recordActivity(
            legacy->record.sessionId, 1, issuedAtUtc,
            sessionService.nextIdleExpiry(legacy->record, issuedAtUtc));
        if (!promoted || promoted.value().idleExpiresAtUtc != SessionTokenService::noTimeoutMarker()
            || promoted.value().absoluteExpiresAtUtc != SessionTokenService::noTimeoutMarker()
            || sessionService.evaluate(promoted.value(), refreshedIdentity.value()->user,
                                       issuedAtUtc.addDays(365)) != SessionState::Active) {
            qCritical() << "旧会话未原子升级为预发布无超时会话";
            return 1;
        }
        auto expiredLegacy = sessionService.issue(refreshedIdentity.value()->user, issuedAtUtc.addSecs(-120));
        if (!expiredLegacy) return 1;
        expiredLegacy->record.idleExpiresAtUtc = issuedAtUtc.addSecs(-30);
        expiredLegacy->record.absoluteExpiresAtUtc = issuedAtUtc.addSecs(60);
        if (!sessionRepository->create(expiredLegacy->record)) return 1;
        const auto rejectedExpired = sessionRepository->recordActivity(
            expiredLegacy->record.sessionId, 1, issuedAtUtc, SessionTokenService::noTimeoutMarker());
        if (rejectedExpired || rejectedExpired.error().code != powercommscada::persistence::DbErrorCode::Conflict) {
            qCritical() << "不应恢复已过期旧会话";
            return 1;
        }
        const auto staleActivity = sessionRepository->recordActivity(
            issued->record.sessionId, 1, activityAtUtc.addSecs(1),
            renewedIdleUtc.addSecs(1));
        if (staleActivity
            || staleActivity.error().code
                   != powercommscada::persistence::DbErrorCode::Conflict) {
            qCritical() << "MySQL Session Repository 未拒绝过期 rowVersion";
            return 1;
        }
        if (sessionService.evaluate(renewed.value(),
                                    refreshedIdentity.value()->user,
                                    activityAtUtc.addSecs(1))
            != SessionState::Active) {
            qCritical() << "持久化会话无法通过服务端状态校验";
            return 1;
        }

        const QDateTime revokedAtUtc = activityAtUtc.addSecs(2);
        const auto revoked = sessionRepository->revokeByTokenHash(
            issued->record.tokenHash, revokedAtUtc, QStringLiteral("logout"));
        if (!revoked || !revoked.value().revokedAtUtc.isValid()
            || revoked.value().revokeReason != QStringLiteral("logout")) {
            qCritical() << "MySQL Session Repository 单会话撤销失败";
            return 1;
        }
        const auto repeatedRevoke = sessionRepository->revokeByTokenHash(
            issued->record.tokenHash, revokedAtUtc, QStringLiteral("logout"));
        if (!repeatedRevoke
            || repeatedRevoke.value().rowVersion != revoked.value().rowVersion) {
            qCritical() << "MySQL Session Repository 撤销不幂等";
            return 1;
        }

        const auto secondIssued = sessionService.issue(
            refreshedIdentity.value()->user, issuedAtUtc.addSecs(3));
        if (!secondIssued || !sessionRepository->create(secondIssued->record)) {
            qCritical() << "MySQL Session Repository 创建第二会话失败";
            return 1;
        }
        const auto revokedAll = sessionRepository->revokeAllForUser(
            identity.user.userId, issuedAtUtc.addSecs(4),
            QStringLiteral("security_change"));
        if (!revokedAll || revokedAll.value() != 1) {
            qCritical() << "MySQL Session Repository 批量撤销范围错误";
            return 1;
        }
        const auto secondLookup = sessionRepository->findByTokenHash(
            secondIssued->record.tokenHash);
        if (!secondLookup || !secondLookup.value().has_value()
            || sessionService.evaluate(secondLookup.value().value(),
                                       refreshedIdentity.value()->user,
                                       issuedAtUtc.addSecs(5))
                   != SessionState::Revoked) {
            qCritical() << "批量撤销后的会话仍可用";
            return 1;
        }

        IntegrationPepperProvider integrationPeppers;
        PasswordHasher integrationHasher;
        const auto loginPassword = integrationHasher.create(
            QStringLiteral("Integration-only-password!"), integrationPeppers);
        const auto dummyPassword = integrationHasher.create(
            QStringLiteral("Dummy-password-never-used!"), integrationPeppers);
        if (!loginPassword.succeeded() || !dummyPassword.succeeded()) {
            qCritical() << "集成测试密码摘要初始化失败";
            return 1;
        }

        const QString authenticationSuffix =
            QUuid::createUuid().toString(QUuid::WithoutBraces).left(12);
        LoginIdentityRecord authenticationIdentity;
        authenticationIdentity.user.userId =
            QStringLiteral("authn-it-%1").arg(authenticationSuffix);
        authenticationIdentity.user.username =
            QStringLiteral("登录用户-%1").arg(authenticationSuffix);
        authenticationIdentity.user.normalizedUsername =
            normalizeUsername(authenticationIdentity.user.username);
        authenticationIdentity.user.displayName = QStringLiteral("认证集成测试用户");
        authenticationIdentity.password = *loginPassword.record;
        const auto createdAuthenticationIdentity =
            identityRepository->create(authenticationIdentity);
        if (!createdAuthenticationIdentity) {
            qCritical() << "认证编排测试用户创建失败";
            return 1;
        }

        RoleDefinition loginRole;
        loginRole.roleId =
            QStringLiteral("role-login-%1").arg(authenticationSuffix);
        loginRole.name = QStringLiteral("认证集成测试运行角色");
        loginRole.permissions = {QStringLiteral("workspace.ops.enter"),
                                 QStringLiteral("identity.password.change_self"),
                                 QStringLiteral("iam.user.read"),
                                 QStringLiteral("project.read")};
        if (!authorizationRepository->createRole(loginRole)) {
            qCritical() << "认证编排测试角色创建失败";
            return 1;
        }
        SubjectRoleScopeBinding loginBinding;
        loginBinding.bindingId =
            QStringLiteral("binding-login-%1").arg(authenticationSuffix);
        loginBinding.subjectType = SubjectType::HumanUser;
        loginBinding.subjectId = authenticationIdentity.user.userId;
        loginBinding.roleId = loginRole.roleId;
        loginBinding.projectId = projectId;
        loginBinding.scopeType = ScopeType::Project;
        loginBinding.scopeId = projectId;
        if (!authorizationRepository->createBinding(loginBinding)) {
            qCritical() << "认证编排测试授权绑定创建失败";
            return 1;
        }
        RoleDefinition secondProjectReadRole;
        secondProjectReadRole.roleId =
            QStringLiteral("role-project-read-%1").arg(authenticationSuffix);
        secondProjectReadRole.name = QStringLiteral("认证测试第二工程只读角色");
        secondProjectReadRole.permissions = {QStringLiteral("project.read")};
        SubjectRoleScopeBinding secondProjectReadBinding = loginBinding;
        secondProjectReadBinding.bindingId =
            QStringLiteral("binding-project-read-%1").arg(authenticationSuffix);
        secondProjectReadBinding.roleId = secondProjectReadRole.roleId;
        secondProjectReadBinding.projectId = otherProject.projectId;
        secondProjectReadBinding.scopeId = otherProject.projectId;
        if (!authorizationRepository->createRole(secondProjectReadRole)
            || !authorizationRepository->createBinding(secondProjectReadBinding)) {
            qCritical() << "认证测试第二工程只读绑定创建失败";
            return 1;
        }

        BoundedPasswordVerificationExecutor passwordExecutor(
            integrationHasher, integrationPeppers, 1, 2);
        LoginAttemptLimiter loginAttempts;
        QVector<WorkspaceDefinition> registeredWorkspaces{
            WorkspaceDefinition{
                QStringLiteral("ops"), QStringLiteral("运行监控"),
                QStringLiteral("workspace.ops.enter"), QStringLiteral("/ops"),
                QStringLiteral("monitor"), 10, true},
            WorkspaceDefinition{
                QStringLiteral("engineering"), QStringLiteral("工程配置"),
                QStringLiteral("workspace.engineering.enter"),
                QStringLiteral("/engineering"), QStringLiteral("engineering"),
                20, true},
        };
        AuthenticationService authenticationService(
            *identityRepository, *authorizationRepository, *sessionRepository,
            passwordExecutor, loginAttempts, *dummyPassword.record,
            registeredWorkspaces, integrationHasher);
        AuthenticationRequest loginRequest{
            authenticationIdentity.user.username,
            QStringLiteral("Integration-only-password!"),
            QStringLiteral("ip:127.0.0.1"),
            QStringLiteral("/ops/overview"),
            QDateTime::currentDateTimeUtc(),
        };
        const auto authenticated =
            authenticationService.authenticate(std::move(loginRequest));
        if (!authenticated.succeeded()
            || authenticated.success->workspaceAccess.decision
                   != powercommscada::identity::WorkspaceEntryDecision::EnterSingle
            || authenticated.success->issuedSession.rawToken.size() != 43) {
            qCritical() << "MySQL 认证编排未成功签发唯一工作区会话";
            return 1;
        }
        const auto persistedLoginSession = sessionRepository->findByTokenHash(
            authenticated.success->issuedSession.record.tokenHash);
        if (!persistedLoginSession || !persistedLoginSession.value().has_value()) {
            qCritical() << "认证编排签发的会话未持久化";
            return 1;
        }

        const QByteArray compositionPepperVariable = QByteArrayLiteral(
            "POWERCOMMSCADA_TEST_IDENTITY_COMPOSITION_PEPPER");
        if (!qputenv(compositionPepperVariable.constData(),
                     QByteArrayLiteral(
                         "integration-test-pepper-not-for-production"))) {
            qCritical() << "无法设置认证组合根测试 pepper";
            return 1;
        }
        const QByteArray compositionBootstrapVariable = QByteArrayLiteral(
            "POWERCOMMSCADA_TEST_IDENTITY_COMPOSITION_BOOTSTRAP");
        if (!qputenv(compositionBootstrapVariable.constData(),
                     QByteArrayLiteral("Probe-Bootstrap-Password!2026"))) {
            qCritical() << "无法设置认证组合根引导口令";
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }
        const auto bootstrapEnvironmentCleanup = qScopeGuard([&] {
            qunsetenv(compositionBootstrapVariable.constData());
        });
        AppConfig::IdentitySettings identitySettings;
        identitySettings.bootstrapDefaultAdministrator = true;
        identitySettings.bootstrapInitialPasswordSecretRef = QStringLiteral(
            "env:POWERCOMMSCADA_TEST_IDENTITY_COMPOSITION_BOOTSTRAP");
        identitySettings.enabled = true;
        identitySettings.mysql.host = config.host;
        identitySettings.mysql.port = config.port;
        identitySettings.mysql.databaseName = config.databaseName;
        identitySettings.mysql.username = config.username;
        identitySettings.mysql.connectOptions = config.connectOptions;
        if (qEnvironmentVariableIsSet(
                "POWERCOMMSCADA_TEST_MYSQL_PASSWORD")) {
            identitySettings.mysql.passwordSecretRef = QStringLiteral(
                "env:POWERCOMMSCADA_TEST_MYSQL_PASSWORD");
        } else {
            identitySettings.mysql.allowEmptyPassword = true;
        }
        identitySettings.passwordPepperSecretRefs.insert(
            QStringLiteral("identity.password.pepper.v1"),
            QStringLiteral(
                "env:POWERCOMMSCADA_TEST_IDENTITY_COMPOSITION_PEPPER"));
        auto authenticationWorker = createMySqlAuthenticationWorker(
            identitySettings,
            std::make_shared<EnvironmentSecretProvider>());
        QString authenticationWorkerError;
        if (!authenticationWorker
            || !authenticationWorker->start(&authenticationWorkerError)) {
            qCritical().noquote()
                << "MySQL 认证组合根启动失败：" << authenticationWorkerError;
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }
        auto defaultAdministratorLogin = authenticationWorker->submit(
            AuthenticationRequest{
                QStringLiteral("admin"), QStringLiteral("Probe-Bootstrap-Password!2026"),
                QStringLiteral("ip:127.0.0.4"), QStringLiteral("/workspaces"), {}});
        if (!defaultAdministratorLogin.accepted()) {
            qCritical() << "MySQL 身份组合根未接受默认管理员登录任务";
            authenticationWorker->stop();
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }
        defaultAdministratorLogin.result.waitForFinished();
        const auto restrictedAdministratorAuthentication =
            defaultAdministratorLogin.result.result();
        if (!restrictedAdministratorAuthentication.succeeded()
            || !restrictedAdministratorAuthentication.success->user.passwordChangeRequired
            || !restrictedAdministratorAuthentication.success->authorization.bindings.isEmpty()
            || !restrictedAdministratorAuthentication.success->workspaceAccess.availableWorkspaces.isEmpty()) {
            qCritical() << "引导管理员未限制为首次改密会话"
                        << "outcome" << int(restrictedAdministratorAuthentication.outcome)
                        << "passwordChangeRequired" << (restrictedAdministratorAuthentication.success && restrictedAdministratorAuthentication.success->user.passwordChangeRequired)
                        << "bindings" << (restrictedAdministratorAuthentication.success ? restrictedAdministratorAuthentication.success->authorization.bindings.size() : -1)
                        << "workspaces" << (restrictedAdministratorAuthentication.success ? restrictedAdministratorAuthentication.success->workspaceAccess.availableWorkspaces.size() : -1);
            authenticationWorker->stop();
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }
        auto initialAdministratorChange = authenticationWorker->submit(
            powercommscada::identity::PasswordChangeRequest{
                restrictedAdministratorAuthentication.success->issuedSession.rawToken,
                QStringLiteral("Probe-Bootstrap-Password!2026"),
                QStringLiteral("Probe-Administrator-Password!2026"), {}});
        if (!initialAdministratorChange.accepted()) {
            qCritical() << "默认管理员首次改密任务未被接受";
            authenticationWorker->stop();
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }
        initialAdministratorChange.result.waitForFinished();
        if (initialAdministratorChange.result.result().outcome
            != powercommscada::identity::PasswordChangeOutcome::Success) {
            qCritical() << "默认管理员首次改密失败";
            authenticationWorker->stop();
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }
        auto activatedAdministratorLogin = authenticationWorker->submit(
            AuthenticationRequest{QStringLiteral("admin"),
                QStringLiteral("Probe-Administrator-Password!2026"),
                QStringLiteral("ip:127.0.0.4"),QStringLiteral("/workspaces"),{}});
        if (!activatedAdministratorLogin.accepted()) {
            qCritical() << "默认管理员改密后登录任务未被接受";
            authenticationWorker->stop();
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }
        activatedAdministratorLogin.result.waitForFinished();
        const auto defaultAdministratorAuthentication =
            activatedAdministratorLogin.result.result();
        if (!defaultAdministratorAuthentication.succeeded()
            || defaultAdministratorAuthentication.success->user.passwordChangeRequired
            || defaultAdministratorAuthentication.success->workspaceAccess.decision
                   != powercommscada::identity::WorkspaceEntryDecision::Choose
            || defaultAdministratorAuthentication.success->workspaceAccess
                       .availableWorkspaces.size() != 3) {
            qCritical() << "默认管理员未获得三个已登记工作区";
            authenticationWorker->stop();
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }
        const QString defaultAdministratorToken =
            defaultAdministratorAuthentication.success->issuedSession.rawToken;
        auto defaultAdministratorLogout = authenticationWorker->submit(
            powercommscada::identity::LogoutRequest{
                defaultAdministratorToken, {}});
        if (!defaultAdministratorLogout.accepted()) {
            qCritical() << "默认管理员测试会话退出失败";
            authenticationWorker->stop();
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }
        defaultAdministratorLogout.result.waitForFinished();
        if (!defaultAdministratorLogout.result.result().succeeded()) {
            qCritical() << "默认管理员测试会话退出失败";
            authenticationWorker->stop();
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }
        auto workerLogin = authenticationWorker->submit(AuthenticationRequest{
            authenticationIdentity.user.username,
            QStringLiteral("Integration-only-password!"),
            QStringLiteral("ip:127.0.0.3"),
            QStringLiteral("/ops/overview"),
            {},
        });
        if (!workerLogin.accepted()) {
            qCritical() << "MySQL 认证组合根未接受登录任务";
            authenticationWorker->stop();
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }
        workerLogin.result.waitForFinished();
        const auto workerAuthentication = workerLogin.result.result();
        if (!workerAuthentication.succeeded()
            || workerAuthentication.success->workspaceAccess.decision
                   != powercommscada::identity::WorkspaceEntryDecision::EnterSingle) {
            qCritical() << "MySQL 认证组合根未签发唯一工作区会话";
            authenticationWorker->stop();
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }
        const QString workerRawToken =
            workerAuthentication.success->issuedSession.rawToken;
        auto workerCurrentSession = authenticationWorker->submit(
            powercommscada::identity::CurrentSessionRequest{
                workerRawToken, {}, true});
        if (!workerCurrentSession.accepted()) {
            qCritical() << "MySQL 身份组合根未接受会话读取任务";
            authenticationWorker->stop();
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }
        workerCurrentSession.result.waitForFinished();
        const auto currentSession = workerCurrentSession.result.result();
        if (!currentSession.succeeded()
            || currentSession.success->user.userId
                   != authenticationIdentity.user.userId
            || currentSession.success->workspaceAccess.decision
                   != powercommscada::identity::WorkspaceEntryDecision::EnterSingle) {
            qCritical() << "MySQL 身份组合根会话读取/续期失败";
            authenticationWorker->stop();
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }

        auto workerLogout = authenticationWorker->submit(
            powercommscada::identity::LogoutRequest{workerRawToken, {}});
        if (!workerLogout.accepted()) {
            qCritical() << "MySQL 身份组合根未接受退出任务";
            authenticationWorker->stop();
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }
        workerLogout.result.waitForFinished();
        if (!workerLogout.result.result().succeeded()) {
            qCritical() << "MySQL 身份组合根退出失败";
            authenticationWorker->stop();
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }

        auto afterLogout = authenticationWorker->submit(
            powercommscada::identity::CurrentSessionRequest{
                workerRawToken, {}, false});
        if (!afterLogout.accepted()) {
            qCritical() << "MySQL 身份组合根未接受退出后会话校验任务";
            authenticationWorker->stop();
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }
        afterLogout.result.waitForFinished();
        if (afterLogout.result.result().outcome
            != powercommscada::identity::CurrentSessionOutcome::InvalidSession) {
            qCritical() << "MySQL 身份组合根退出后会话仍然有效";
            authenticationWorker->stop();
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }

        auto repeatedLogout = authenticationWorker->submit(
            powercommscada::identity::LogoutRequest{workerRawToken, {}});
        if (!repeatedLogout.accepted()) {
            qCritical() << "MySQL 身份组合根未接受重复退出任务";
            authenticationWorker->stop();
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }
        repeatedLogout.result.waitForFinished();
        if (!repeatedLogout.result.result().succeeded()) {
            qCritical() << "MySQL 身份组合根重复退出不幂等";
            authenticationWorker->stop();
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }
        if (!authenticationWorker->stop(&authenticationWorkerError)) {
            qCritical().noquote()
                << "MySQL 认证组合根停止失败：" << authenticationWorkerError;
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }

        AppConfig httpApplicationConfig;
        httpApplicationConfig.http.listenAddress = QStringLiteral("127.0.0.1");
        httpApplicationConfig.http.port = 0;
        httpApplicationConfig.identity = identitySettings;
        httpApplicationConfig.identity.allowedOrigins = {
            QStringLiteral("https://scada.example.com")};
        powercommscada::app::Application httpApplication(httpApplicationConfig);
        QString httpApplicationError;
        if (!httpApplication.start(&httpApplicationError)) {
            qCritical().noquote()
                << "MySQL 认证 HTTP 应用启动失败：" << httpApplicationError;
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }

        QNetworkAccessManager httpClient;
        const QUrl loginUrl(QStringLiteral(
            "http://127.0.0.1:%1/api/v1/auth/login")
                                .arg(httpApplication.listeningPort()));
        const QByteArray loginBody = QJsonDocument(QJsonObject{
            {QStringLiteral("schemaVersion"), QStringLiteral("1")},
            {QStringLiteral("username"), authenticationIdentity.user.username},
            {QStringLiteral("password"),
             QStringLiteral("Integration-only-password!")},
            {QStringLiteral("returnPath"), QStringLiteral("/ops/overview")},
        }).toJson(QJsonDocument::Compact);
        const QList<QPair<QByteArray, QByteArray>> browserHeaders{
            {QByteArrayLiteral("Origin"),
             QByteArrayLiteral("https://scada.example.com")},
            {QByteArrayLiteral("Content-Type"),
             QByteArrayLiteral("application/json")},
        };
        const HttpResult httpLogin = sendHttp(
            &httpClient, QByteArrayLiteral("POST"), loginUrl, loginBody,
            browserHeaders);
        const QByteArray sessionCookie = cookieFromResponse(
            httpLogin,
            powercommscada::app::AuthenticationHttpApi::sessionCookieName());
        const QByteArray csrfValue = QJsonDocument::fromJson(httpLogin.body)
                                         .object()
                                         .value(QStringLiteral("csrfToken"))
                                         .toString()
                                         .toLatin1();
        if (!httpLogin.completed || httpLogin.status != 200
            || sessionCookie.isEmpty() || csrfValue.isEmpty()
            || httpLogin.body.contains(sessionCookie.mid(sessionCookie.indexOf('=') + 1))) {
            QStringList headerNames;
            for (const auto &header : httpLogin.headers)
                headerNames.push_back(QString::fromLatin1(header.first));
            qCritical() << "MySQL 认证 HTTP 登录/Cookie 签发失败"
                        << "completed=" << httpLogin.completed
                        << "status=" << httpLogin.status
                        << "headerCount=" << httpLogin.headers.size()
                        << "hasSessionCookie=" << !sessionCookie.isEmpty()
                        << "hasCsrfToken=" << !csrfValue.isEmpty()
                        << "headerNames=" << headerNames
                        << "code="
                        << QJsonDocument::fromJson(httpLogin.body).object()
                               .value(QStringLiteral("code")).toString();
            httpApplication.stop();
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }

        const QByteArray cookieHeader = sessionCookie;
        const QUrl meUrl(QStringLiteral(
            "http://127.0.0.1:%1/api/v1/auth/me")
                             .arg(httpApplication.listeningPort()));
        const HttpResult httpMe = sendHttp(
            &httpClient, QByteArrayLiteral("GET"), meUrl, {},
            {{QByteArrayLiteral("Cookie"), cookieHeader}});
        if (!httpMe.completed || httpMe.status != 200) {
            qCritical() << "MySQL 认证 HTTP 当前会话读取失败";
            httpApplication.stop();
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }

        const QUrl draftListUrl(QStringLiteral(
            "http://127.0.0.1:%1/api/v1/draft-revisions/list?projectId=%2&limit=1")
            .arg(httpApplication.listeningPort()).arg(projectId));
        const auto deniedDraftList = sendHttp(&httpClient, QByteArrayLiteral("GET"), draftListUrl, {},
            {{QByteArrayLiteral("Cookie"), cookieHeader}});
        QNetworkAccessManager administratorClient;
        const QByteArray administratorLoginBody = QJsonDocument(QJsonObject{
            {QStringLiteral("schemaVersion"), QStringLiteral("1")},
            {QStringLiteral("username"), QStringLiteral("admin")},
            {QStringLiteral("password"), QStringLiteral("Probe-Administrator-Password!2026")},
            {QStringLiteral("returnPath"), QStringLiteral("/engineering")}}).toJson(QJsonDocument::Compact);
        const auto administratorLogin = sendHttp(&administratorClient, QByteArrayLiteral("POST"),
            loginUrl, administratorLoginBody, browserHeaders);
        const auto administratorCookie = cookieFromResponse(administratorLogin,
            powercommscada::app::AuthenticationHttpApi::sessionCookieName());
        // The bootstrap administrator is scoped to default-project; its role
        // must not become a shortcut into the unrelated test projects.
        const QUrl administratorDraftListUrl(QStringLiteral(
            "http://127.0.0.1:%1/api/v1/draft-revisions/list?projectId=default-project&limit=1")
            .arg(httpApplication.listeningPort()));
        const auto initiallyEmptyList = sendHttp(&administratorClient, QByteArrayLiteral("GET"), administratorDraftListUrl, {},
            {{QByteArrayLiteral("Cookie"), administratorCookie}});
        const auto initialDraftPayload = QJsonDocument::fromJson(initiallyEmptyList.body).object();
        const auto defaultAfterRead = repository->findById(QStringLiteral("default-project"));
        const QString httpDraftId = QStringLiteral("http-list-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        const QUrl httpDraftCreateUrl(QStringLiteral("http://127.0.0.1:%1/api/v1/draft-revisions")
            .arg(httpApplication.listeningPort()));
        const auto httpDraftCreate = sendHttp(&administratorClient, QByteArrayLiteral("POST"), httpDraftCreateUrl,
            QJsonDocument(QJsonObject{
                {QStringLiteral("schemaVersion"), QStringLiteral("1")},
                {QStringLiteral("projectId"), QStringLiteral("default-project")},
                {QStringLiteral("revisionId"), httpDraftId},
                {QStringLiteral("expectedActiveRevisionId"), QJsonValue(QJsonValue::Null)},
                {QStringLiteral("expectedProjectRowVersion"), initialDraftPayload.value(QStringLiteral("projectRowVersion"))},
                {QStringLiteral("changeNote"), QStringLiteral("")}}).toJson(QJsonDocument::Compact),
            {{QByteArrayLiteral("Cookie"), administratorCookie},
             {QByteArrayLiteral("Origin"), QByteArrayLiteral("https://scada.example.com")},
             {QByteArrayLiteral("Content-Type"), QByteArrayLiteral("application/json")},
             {QByteArrayLiteral("X-CSRF-Token"), QJsonDocument::fromJson(administratorLogin.body).object()
                 .value(QStringLiteral("csrfToken")).toString().toLatin1()}});
        const auto actualDraftList = sendHttp(&administratorClient, QByteArrayLiteral("GET"), administratorDraftListUrl, {},
            {{QByteArrayLiteral("Cookie"), administratorCookie}});
        const auto actualDraftPayload = QJsonDocument::fromJson(actualDraftList.body).object();
        const auto actualDraftRows = actualDraftPayload.value(QStringLiteral("drafts")).toArray();
        const auto actualListProject = repository->findById(QStringLiteral("default-project"));
        if (!deniedDraftList.completed || deniedDraftList.status != 403
            || !administratorLogin.completed || administratorLogin.status != 200 || administratorCookie.isEmpty()
            || !initiallyEmptyList.completed || initiallyEmptyList.status != 200
            || !initialDraftPayload.value(QStringLiteral("drafts")).toArray().isEmpty()
            || !defaultAfterRead || !defaultAfterRead.value() || defaultAfterRead.value()->rowVersion != 1
            || !httpDraftCreate.completed || httpDraftCreate.status != 201
            || !actualDraftList.completed || actualDraftList.status != 200 || actualDraftRows.size() != 1
            || actualDraftPayload.value(QStringLiteral("projectId")).toString() != QStringLiteral("default-project")
            || !actualDraftPayload.value(QStringLiteral("activeRevisionId")).isNull()
            || !actualDraftPayload.value(QStringLiteral("nextBeforeRevisionNumber")).isNull()
            || actualDraftRows.first().toObject().value(QStringLiteral("revisionId")).toString() != httpDraftId
            || !actualDraftRows.first().toObject().value(QStringLiteral("changeNote")).toString().isEmpty()
            || actualDraftRows.first().toObject().value(QStringLiteral("status")).toString() != QStringLiteral("draft")
            || !actualListProject || !actualListProject.value()
            || actualDraftPayload.value(QStringLiteral("projectRowVersion")).toString()
                != QString::number(actualListProject.value()->rowVersion)
            || actualDraftList.body.contains("forwardRuntimeModel")) {
            qCritical() << "MySQL 真实草稿列表 HTTP 路由、授权或轻元数据失败"
                << "denied=" << deniedDraftList.status << "login=" << administratorLogin.status
                << "initial=" << initiallyEmptyList.status << "created=" << httpDraftCreate.status
                << "listed=" << actualDraftList.status;
            httpApplication.stop();
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }

        const QUrl projectsUrl(QStringLiteral(
            "http://127.0.0.1:%1/api/v1/projects?limit=1")
            .arg(httpApplication.listeningPort()));
        const HttpResult firstProjects = sendHttp(
            &httpClient, QByteArrayLiteral("GET"), projectsUrl, {},
            {{QByteArrayLiteral("Cookie"), cookieHeader}});
        const QJsonObject firstProjectsPayload =
            QJsonDocument::fromJson(firstProjects.body).object();
        const QJsonArray firstProjectRows = firstProjectsPayload
            .value(QStringLiteral("projects")).toArray();
        const QString firstProjectId = firstProjectRows.isEmpty()
            ? QString() : firstProjectRows.first().toObject()
                              .value(QStringLiteral("projectId")).toString();
        const QString nextProjectCursor = firstProjectsPayload
            .value(QStringLiteral("nextAfterProjectId")).toString();
        if (!firstProjects.completed || firstProjects.status != 200
            || firstProjectRows.size() != 1 || firstProjectId.isEmpty()
            || nextProjectCursor != firstProjectId
            || firstProjects.body.contains("derivedKey")) {
            qCritical() << "MySQL 授权工程目录首分页失败"
                        << firstProjects.status;
            httpApplication.stop();
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }
        const QUrl nextProjectsUrl(QStringLiteral(
            "http://127.0.0.1:%1/api/v1/projects?limit=1&afterProjectId=%2")
            .arg(httpApplication.listeningPort())
            .arg(nextProjectCursor));
        const HttpResult nextProjects = sendHttp(
            &httpClient, QByteArrayLiteral("GET"), nextProjectsUrl, {},
            {{QByteArrayLiteral("Cookie"), cookieHeader}});
        const QJsonArray secondProjectRows = QJsonDocument::fromJson(
            nextProjects.body).object().value(QStringLiteral("projects")).toArray();
        const QString secondProjectId = secondProjectRows.isEmpty()
            ? QString() : secondProjectRows.first().toObject()
                              .value(QStringLiteral("projectId")).toString();
        if (!nextProjects.completed || nextProjects.status != 200
            || secondProjectRows.size() != 1
            || QSet<QString>{firstProjectId, secondProjectId}
                   != QSet<QString>{projectId, otherProject.projectId}
            || !QJsonDocument::fromJson(nextProjects.body).object()
                    .value(QStringLiteral("nextAfterProjectId")).isNull()) {
            qCritical() << "MySQL 授权工程目录游标分页失败"
                        << nextProjects.status;
            httpApplication.stop();
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }

        const QUrl userLookupUrl(QStringLiteral(
            "http://127.0.0.1:%1/api/v1/iam/users?projectId=%2&userId=%3")
            .arg(httpApplication.listeningPort())
            .arg(projectId, authenticationIdentity.user.userId));
        const HttpResult userLookup = sendHttp(
            &httpClient, QByteArrayLiteral("GET"), userLookupUrl, {},
            {{QByteArrayLiteral("Cookie"), cookieHeader}});
        const QJsonObject userLookupPayload =
            QJsonDocument::fromJson(userLookup.body).object();
        if (!userLookup.completed || userLookup.status != 200
            || userLookupPayload.value(QStringLiteral("projectId")).toString()
                   != projectId
            || userLookupPayload.value(QStringLiteral("user")).toObject()
                   .value(QStringLiteral("userId")).toString()
                   != authenticationIdentity.user.userId
            || userLookup.body.contains("derivedKey")) {
            qCritical() << "MySQL 授权用户查询失败" << userLookup.status;
            httpApplication.stop();
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }

        const QUrl crossProjectLookupUrl(QStringLiteral(
            "http://127.0.0.1:%1/api/v1/iam/users?projectId=%2&userId=%3")
            .arg(httpApplication.listeningPort())
            .arg(otherProject.projectId, authenticationIdentity.user.userId));
        const HttpResult crossProjectLookup = sendHttp(
            &httpClient, QByteArrayLiteral("GET"), crossProjectLookupUrl, {},
            {{QByteArrayLiteral("Cookie"), cookieHeader}});
        const QUrl missingUserLookupUrl(QStringLiteral(
            "http://127.0.0.1:%1/api/v1/iam/users?projectId=%2&userId=missing-user")
            .arg(httpApplication.listeningPort())
            .arg(projectId));
        const HttpResult missingUserLookup = sendHttp(
            &httpClient, QByteArrayLiteral("GET"), missingUserLookupUrl, {},
            {{QByteArrayLiteral("Cookie"), cookieHeader}});
        if (!crossProjectLookup.completed || crossProjectLookup.status != 403
            || !missingUserLookup.completed || missingUserLookup.status != 404) {
            qCritical() << "MySQL 用户查询工程范围或不存在目标判定失败"
                        << crossProjectLookup.status << missingUserLookup.status;
            httpApplication.stop();
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }

        const QUrl userDirectoryUrl(QStringLiteral(
            "http://127.0.0.1:%1/api/v1/iam/users?projectId=%2&limit=1")
            .arg(httpApplication.listeningPort())
            .arg(projectId));
        const HttpResult userDirectory = sendHttp(
            &httpClient, QByteArrayLiteral("GET"), userDirectoryUrl, {},
            {{QByteArrayLiteral("Cookie"), cookieHeader}});
        const QJsonObject directoryPayload =
            QJsonDocument::fromJson(userDirectory.body).object();
        const QJsonArray directoryUsers =
            directoryPayload.value(QStringLiteral("users")).toArray();
        const QString firstDirectoryId = directoryUsers.isEmpty()
            ? QString() : directoryUsers.first().toObject()
                              .value(QStringLiteral("userId")).toString();
        if (!userDirectory.completed || userDirectory.status != 200
            || directoryUsers.size() != 1 || firstDirectoryId.isEmpty()
            || userDirectory.body.contains("derivedKey")) {
            qCritical() << "MySQL 用户目录首分页失败" << userDirectory.status;
            httpApplication.stop();
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }
        const QString nextDirectoryCursor = directoryPayload
            .value(QStringLiteral("nextAfterUserId")).toString();
        if (!nextDirectoryCursor.isEmpty()) {
            const QUrl nextDirectoryUrl(QStringLiteral(
                "http://127.0.0.1:%1/api/v1/iam/users?projectId=%2&limit=1&afterUserId=%3")
                .arg(httpApplication.listeningPort())
                .arg(projectId, nextDirectoryCursor));
            const HttpResult nextDirectory = sendHttp(
                &httpClient, QByteArrayLiteral("GET"), nextDirectoryUrl, {},
                {{QByteArrayLiteral("Cookie"), cookieHeader}});
            const QJsonArray nextUsers = QJsonDocument::fromJson(nextDirectory.body)
                .object().value(QStringLiteral("users")).toArray();
            if (!nextDirectory.completed || nextDirectory.status != 200
                || nextDirectoryCursor != firstDirectoryId
                || nextUsers.size() != 1
                || nextUsers.first().toObject()
                       .value(QStringLiteral("userId")).toString()
                       <= firstDirectoryId) {
                qCritical() << "MySQL 用户目录键集分页失败" << nextDirectory.status;
                httpApplication.stop();
                qunsetenv(compositionPepperVariable.constData());
                return 1;
            }
        }
        const QUrl crossProjectDirectoryUrl(QStringLiteral(
            "http://127.0.0.1:%1/api/v1/iam/users?projectId=%2")
            .arg(httpApplication.listeningPort())
            .arg(otherProject.projectId));
        const HttpResult crossProjectDirectory = sendHttp(
            &httpClient, QByteArrayLiteral("GET"), crossProjectDirectoryUrl, {},
            {{QByteArrayLiteral("Cookie"), cookieHeader}});
        if (!crossProjectDirectory.completed || crossProjectDirectory.status != 403) {
            qCritical() << "跨工程用户目录未被拒绝"
                        << crossProjectDirectory.status;
            httpApplication.stop();
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }

        const QUrl logoutUrl(QStringLiteral(
            "http://127.0.0.1:%1/api/v1/auth/logout")
                                 .arg(httpApplication.listeningPort()));
        const HttpResult httpLogout = sendHttp(
            &httpClient, QByteArrayLiteral("POST"), logoutUrl, {},
            {{QByteArrayLiteral("Origin"),
              QByteArrayLiteral("https://scada.example.com")},
             {QByteArrayLiteral("Cookie"), cookieHeader},
             {QByteArrayLiteral("X-CSRF-Token"), csrfValue}});
        if (!httpLogout.completed || httpLogout.status != 200) {
            qCritical() << "MySQL 认证 HTTP 退出失败";
            httpApplication.stop();
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }
        const HttpResult httpAfterLogout = sendHttp(
            &httpClient, QByteArrayLiteral("GET"), meUrl, {},
            {{QByteArrayLiteral("Cookie"), cookieHeader}});
        if (!httpAfterLogout.completed || httpAfterLogout.status != 401) {
            qCritical() << "MySQL 认证 HTTP 退出后会话仍然有效";
            httpApplication.stop();
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }

        const HttpResult changeLogin = sendHttp(
            &httpClient, QByteArrayLiteral("POST"), loginUrl, loginBody,
            browserHeaders);
        const QByteArray changeCookie = cookieFromResponse(
            changeLogin,
            powercommscada::app::AuthenticationHttpApi::sessionCookieName());
        const QByteArray changeCsrf = QJsonDocument::fromJson(changeLogin.body)
                                          .object()
                                          .value(QStringLiteral("csrfToken"))
                                          .toString().toLatin1();
        if (changeLogin.status != 200 || changeCookie.isEmpty()
            || changeCsrf.isEmpty()) {
            qCritical() << "改密前重新登录失败";
            httpApplication.stop();
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }
        const HttpResult parallelLogin = sendHttp(
            &httpClient, QByteArrayLiteral("POST"), loginUrl, loginBody,
            browserHeaders);
        const QByteArray parallelCookie = cookieFromResponse(
            parallelLogin,
            powercommscada::app::AuthenticationHttpApi::sessionCookieName());
        if (parallelLogin.status != 200 || parallelCookie.isEmpty()) {
            qCritical() << "无法创建改密前第二会话";
            httpApplication.stop();
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }
        const QUrl changeUrl(QStringLiteral(
            "http://127.0.0.1:%1/api/v1/auth/password")
                                 .arg(httpApplication.listeningPort()));
        const QByteArray changeBody = QJsonDocument(QJsonObject{
            {QStringLiteral("schemaVersion"), QStringLiteral("1")},
            {QStringLiteral("currentPassword"),
             QStringLiteral("Integration-only-password!")},
            {QStringLiteral("newPassword"),
             QStringLiteral("Integration-new-password!")},
        }).toJson(QJsonDocument::Compact);
        const QList<QPair<QByteArray, QByteArray>> changeHeaders{
            {QByteArrayLiteral("Origin"),
             QByteArrayLiteral("https://scada.example.com")},
            {QByteArrayLiteral("Content-Type"),
             QByteArrayLiteral("application/json")},
            {QByteArrayLiteral("Cookie"), changeCookie},
            {QByteArrayLiteral("X-CSRF-Token"), changeCsrf},
        };
        auto missingCsrfHeaders = changeHeaders;
        missingCsrfHeaders.removeLast();
        const HttpResult noCsrf = sendHttp(
            &httpClient, QByteArrayLiteral("POST"), changeUrl, changeBody,
            missingCsrfHeaders);
        const QByteArray wrongBody = QJsonDocument(QJsonObject{
            {QStringLiteral("schemaVersion"), QStringLiteral("1")},
            {QStringLiteral("currentPassword"), QStringLiteral("wrong-password")},
            {QStringLiteral("newPassword"),
             QStringLiteral("Integration-new-password!")},
        }).toJson(QJsonDocument::Compact);
        const HttpResult wrongCurrent = sendHttp(
            &httpClient, QByteArrayLiteral("POST"), changeUrl, wrongBody,
            changeHeaders);
        const HttpResult changed = sendHttp(
            &httpClient, QByteArrayLiteral("POST"), changeUrl, changeBody,
            changeHeaders);
        const HttpResult oldSession = sendHttp(
            &httpClient, QByteArrayLiteral("GET"), meUrl, {},
            {{QByteArrayLiteral("Cookie"), changeCookie}});
        const HttpResult parallelOldSession = sendHttp(
            &httpClient, QByteArrayLiteral("GET"), meUrl, {},
            {{QByteArrayLiteral("Cookie"), parallelCookie}});
        if (noCsrf.status != 403 || wrongCurrent.status != 403
            || changed.status != 200 || oldSession.status != 401
            || parallelOldSession.status != 401) {
            qCritical() << "改密 HTTP/CSRF/旧会话失效语义失败"
                        << noCsrf.status << wrongCurrent.status
                        << changed.status << oldSession.status
                        << parallelOldSession.status;
            httpApplication.stop();
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }
        const HttpResult oldPasswordLogin = sendHttp(
            &httpClient, QByteArrayLiteral("POST"), loginUrl, loginBody,
            browserHeaders);
        const QByteArray newLoginBody = QJsonDocument(QJsonObject{
            {QStringLiteral("schemaVersion"), QStringLiteral("1")},
            {QStringLiteral("username"), authenticationIdentity.user.username},
            {QStringLiteral("password"),
             QStringLiteral("Integration-new-password!")},
        }).toJson(QJsonDocument::Compact);
        const HttpResult newPasswordLogin = sendHttp(
            &httpClient, QByteArrayLiteral("POST"), loginUrl, newLoginBody,
            browserHeaders);
        if (oldPasswordLogin.status != 401 || newPasswordLogin.status != 200) {
            qCritical() << "改密后新旧密码登录语义失败"
                        << oldPasswordLogin.status << newPasswordLogin.status;
            httpApplication.stop();
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }

        LoginIdentityRecord unprivilegedIdentity;
        unprivilegedIdentity.user.userId =
            QStringLiteral("no-change-it-%1").arg(authenticationSuffix);
        unprivilegedIdentity.user.username =
            QStringLiteral("只读用户-%1").arg(authenticationSuffix);
        unprivilegedIdentity.user.normalizedUsername =
            normalizeUsername(unprivilegedIdentity.user.username);
        unprivilegedIdentity.user.displayName = QStringLiteral("改密越权测试用户");
        unprivilegedIdentity.password = *loginPassword.record;
        SubjectRoleScopeBinding unprivilegedBinding = loginBinding;
        unprivilegedBinding.bindingId =
            QStringLiteral("no-change-binding-%1").arg(authenticationSuffix);
        unprivilegedBinding.subjectId = unprivilegedIdentity.user.userId;
        unprivilegedBinding.roleId = viewerRole.roleId;
        if (!identityRepository->create(unprivilegedIdentity)
            || !authorizationRepository->createBinding(unprivilegedBinding)) {
            qCritical() << "无法创建改密越权测试主体";
            httpApplication.stop();
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }
        const QByteArray unprivilegedLoginBody = QJsonDocument(QJsonObject{
            {QStringLiteral("schemaVersion"), QStringLiteral("1")},
            {QStringLiteral("username"), unprivilegedIdentity.user.username},
            {QStringLiteral("password"),
             QStringLiteral("Integration-only-password!")},
        }).toJson(QJsonDocument::Compact);
        const HttpResult unprivilegedLogin = sendHttp(
            &httpClient, QByteArrayLiteral("POST"), loginUrl,
            unprivilegedLoginBody, browserHeaders);
        const QByteArray unprivilegedCookie = cookieFromResponse(
            unprivilegedLogin,
            powercommscada::app::AuthenticationHttpApi::sessionCookieName());
        const HttpResult deniedUserLookup = sendHttp(
            &httpClient, QByteArrayLiteral("GET"), userLookupUrl, {},
            {{QByteArrayLiteral("Cookie"), unprivilegedCookie}});
        const HttpResult deniedUserDirectory = sendHttp(
            &httpClient, QByteArrayLiteral("GET"), userDirectoryUrl, {},
            {{QByteArrayLiteral("Cookie"), unprivilegedCookie}});
        const HttpResult deniedProjects = sendHttp(
            &httpClient, QByteArrayLiteral("GET"), projectsUrl, {},
            {{QByteArrayLiteral("Cookie"), unprivilegedCookie}});
        const QByteArray unprivilegedCsrf = QJsonDocument::fromJson(
            unprivilegedLogin.body).object()
                                        .value(QStringLiteral("csrfToken"))
                                        .toString().toLatin1();
        auto unprivilegedHeaders = changeHeaders;
        unprivilegedHeaders[2].second = unprivilegedCookie;
        unprivilegedHeaders[3].second = unprivilegedCsrf;
        const HttpResult deniedChange = sendHttp(
            &httpClient, QByteArrayLiteral("POST"), changeUrl, changeBody,
            unprivilegedHeaders);
        if (unprivilegedLogin.status != 200 || unprivilegedCookie.isEmpty()
            || deniedUserLookup.status != 403
            || deniedUserDirectory.status != 403
            || deniedProjects.status != 403
            || deniedChange.status != 403) {
            qCritical() << "未授权账号能够调用用户查询或改密接口"
                        << unprivilegedLogin.status << deniedUserLookup.status
                        << deniedUserDirectory.status << deniedProjects.status
                        << deniedChange.status;
            httpApplication.stop();
            qunsetenv(compositionPepperVariable.constData());
            return 1;
        }
        httpApplication.stop();
        qunsetenv(compositionPepperVariable.constData());

        AuthenticationRequest wrongPasswordRequest{
            authenticationIdentity.user.username,
            QStringLiteral("incorrect-password"),
            QStringLiteral("ip:127.0.0.2"),
            {},
            QDateTime::currentDateTimeUtc(),
        };
        const auto rejected = authenticationService.authenticate(
            std::move(wrongPasswordRequest));
        if (rejected.outcome != AuthenticationOutcome::InvalidCredentials
            || rejected.success.has_value()) {
            qCritical() << "MySQL 认证编排未统一拒绝错误密码";
            return 1;
        }

        // Isolated branch: exercise deletion without changing earlier publication baselines.
        const auto deleteProjectBefore = repository->findById(projectId);
        const auto deleteBase = revisions->findById(inputChild.revisionId);
        if (!deleteProjectBefore || !deleteProjectBefore.value() || !deleteBase || !deleteBase.value()) {
            qCritical() << "删除测试无法读取工程或基线";
            return 1;
        }
        powercommscada::project::ProjectRevision deleteDraft;
        deleteDraft.projectId = projectId;
        deleteDraft.revisionId = QStringLiteral("delete-it-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        deleteDraft.basedOnRevisionId = inputChild.revisionId;
        deleteDraft.changeNote = QStringLiteral("验证草稿通道删除与引用保护");
        const auto deleteRevision = revisions->createDraft(deleteDraft,
            deleteProjectBefore.value()->rowVersion, deleteBase.value()->rowVersion);
        if (!deleteRevision) {
            qCritical() << "无法创建删除测试草稿" << deleteRevision.error().diagnosticCode;
            return 1;
        }
        const auto deleteChannel = [&](quint64 revisionVersion, quint64 channelVersion) {
            return channels->deleteInDraft(projectId, deleteDraft.revisionId, channel.channelId,
                revisionVersion, channelVersion);
        };
        const auto wrongDeleteProject = channels->deleteInDraft(otherProject.projectId,
            deleteDraft.revisionId, channel.channelId, 1, 1);
        const auto missingDelete = channels->deleteInDraft(projectId,
            deleteDraft.revisionId, QStringLiteral("missing-channel"), 1, 1);
        const auto staleDeleteRevision = deleteChannel(2, 1);
        const auto staleDeleteChannel = deleteChannel(1, 2);
        const auto enabledReference = deleteChannel(1, 1);
        if (wrongDeleteProject || wrongDeleteProject.error().code != powercommscada::persistence::DbErrorCode::InvalidData
            || missingDelete || missingDelete.error().code != powercommscada::persistence::DbErrorCode::NotFound
            || staleDeleteRevision || staleDeleteRevision.error().code != powercommscada::persistence::DbErrorCode::Conflict
            || staleDeleteChannel || staleDeleteChannel.error().code != powercommscada::persistence::DbErrorCode::Conflict
            || enabledReference || enabledReference.error().diagnosticCode != QStringLiteral("CHANNEL_REFERENCED")) {
            qCritical() << "MySQL 通道删除范围、双版本或启用引用保护失败";
            return 1;
        }
        const auto deletePoint = points->find(deleteDraft.revisionId, point.pointId);
        if (!deletePoint || !deletePoint.value()) {
            qCritical() << "删除测试未继承输入点";
            return 1;
        }
        auto disabledInputPoint = *deletePoint.value();
        disabledInputPoint.iec104Inputs[0].enabled = false;
        const auto disabledDeletePoint = points->updateInDraft(disabledInputPoint, 1, 1);
        if (!disabledDeletePoint) {
            qCritical() << "删除测试无法禁用绑定" << disabledDeletePoint.error().diagnosticCode;
            return 1;
        }
        const auto disabledReference = deleteChannel(2, 1);
        const auto disabledReferencePoints = points->list(deleteDraft.revisionId, {}, channel.channelId, 1);
        const auto afterRejectedDelete = revisions->findById(deleteDraft.revisionId);
        if (disabledReference || disabledReference.error().diagnosticCode != QStringLiteral("CHANNEL_REFERENCED")
            || !disabledReferencePoints || disabledReferencePoints.value().size() != 1
            || disabledReferencePoints.value().first().pointId != point.pointId
            || disabledReferencePoints.value().first().iec104Inputs.size() != 1
            || disabledReferencePoints.value().first().iec104Inputs.first().enabled
            || !afterRejectedDelete || !afterRejectedDelete.value() || afterRejectedDelete.value()->rowVersion != 2) {
            qCritical() << "MySQL 删除未保护禁用绑定或失败改变了草稿版本";
            return 1;
        }
        disabledInputPoint.iec104Inputs.clear();
        const auto staleDetachRevision = points->updateInDraft(disabledInputPoint, 1, 2);
        const auto staleDetachPoint = points->updateInDraft(disabledInputPoint, 2, 1);
        const auto stillReferencedPoints = points->list(deleteDraft.revisionId, {}, channel.channelId, 1);
        if (staleDetachRevision || staleDetachRevision.error().code != powercommscada::persistence::DbErrorCode::Conflict
            || staleDetachPoint || staleDetachPoint.error().code != powercommscada::persistence::DbErrorCode::Conflict
            || !stillReferencedPoints || stillReferencedPoints.value().size() != 1
            || stillReferencedPoints.value().first().iec104Inputs.size() != 1) {
            qCritical() << "MySQL 过期点位修改移除了通道引用";
            return 1;
        }
        const auto clearedDeletePoint = points->updateInDraft(disabledInputPoint, 2, 2);
        const auto detachedChannelPoints = points->list(deleteDraft.revisionId, {}, channel.channelId, 1);
        const auto detachedPoint = points->find(deleteDraft.revisionId, point.pointId);
        if (!clearedDeletePoint || clearedDeletePoint.value().rowVersion != 3
            || !detachedChannelPoints || !detachedChannelPoints.value().isEmpty()
            || !detachedPoint || !detachedPoint.value()
            || detachedPoint.value()->pointId != point.pointId
            || detachedPoint.value()->type != deletePoint.value()->type
            || !detachedPoint.value()->iec104Inputs.isEmpty()) {
            qCritical() << "删除测试无法移除绑定"
                        << (clearedDeletePoint ? QStringLiteral("write-ok")
                                               : clearedDeletePoint.error().diagnosticCode);
            return 1;
        }
        const auto artifactBeforeDelete = revisions->saveDraftForwardRuntimeModel(deleteDraft.revisionId, 3, runtimeModel);
        if (!artifactBeforeDelete || !artifactBeforeDelete.value().hasCurrentForwardRuntimeArtifact()) {
            qCritical() << "删除测试无法保存生效工件";
            return 1;
        }
        const auto removedChannel = deleteChannel(4, 1);
        const auto removedRow = channels->find(deleteDraft.revisionId, channel.channelId);
        const auto afterDeletedDraft = revisions->findById(deleteDraft.revisionId);
        const auto repeatedDelete = deleteChannel(5, 1);
        const auto baseChannelAfterDelete = channels->find(inputChild.revisionId, channel.channelId);
        const auto deleteProjectAfter = repository->findById(projectId);
        const auto publishedDelete = channels->deleteInDraft(soloDraft.projectId, soloDraft.revisionId, channel.channelId, 1, 1);
        if (!removedChannel || removedChannel.value() != 5 || !removedRow || removedRow.value()
            || !afterDeletedDraft || !afterDeletedDraft.value() || afterDeletedDraft.value()->rowVersion != 5
            || afterDeletedDraft.value()->hasCurrentForwardRuntimeArtifact()
            || repeatedDelete || repeatedDelete.error().code != powercommscada::persistence::DbErrorCode::NotFound
            || !baseChannelAfterDelete || !baseChannelAfterDelete.value()
            || !deleteProjectAfter || !deleteProjectAfter.value()
            || deleteProjectAfter.value()->activeRevisionId != deleteProjectBefore.value()->activeRevisionId
            || publishedDelete || publishedDelete.error().code != powercommscada::persistence::DbErrorCode::Conflict) {
            qCritical() << "MySQL 删除事务、工件失效、基线隔离或已发布版本保护失败";
            return 1;
        }
        // Discovery pagination has its own disposable project so these writes do
        // not alter the version expectations of the preceding repository tests.
        {
            Project discoveryProject;
            discoveryProject.projectId = QStringLiteral("draft-list-it-%1")
                .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
            discoveryProject.name = QStringLiteral("草稿列表分页测试");
            const auto discoveryCreated = repository->create(discoveryProject);
            if (!discoveryCreated) return 1;
            QList<QString> discoveryIds;
            for (quint64 number = 1; number <= 3; ++number) {
                powercommscada::project::ProjectRevision candidate;
                candidate.projectId = discoveryProject.projectId;
                candidate.revisionId = QStringLiteral("list-draft-%1")
                    .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
                candidate.changeNote = QStringLiteral("草稿 %1").arg(number);
                const auto created = revisions->createDraft(candidate, number, 0);
                if (!created || created.value().revisionNumber != number) return 1;
                discoveryIds.append(candidate.revisionId);
            }
            const auto discoveryBefore = repository->findById(discoveryProject.projectId);
            const auto allDrafts = revisions->listCurrentDrafts(discoveryProject.projectId);
            const auto firstPage = revisions->listCurrentDrafts(discoveryProject.projectId, 0, 1);
            const auto secondPage = revisions->listCurrentDrafts(discoveryProject.projectId, 3, 1);
            const auto lastPage = revisions->listCurrentDrafts(discoveryProject.projectId, 2, 1);
            const auto noPage = revisions->listCurrentDrafts(discoveryProject.projectId, 1, 1);
            const auto discoveryAfter = repository->findById(discoveryProject.projectId);
            const auto missingDraftProject = revisions->listCurrentDrafts(QStringLiteral("missing-draft-list-it"));
            const auto invalidDraftLimit = revisions->listCurrentDrafts(discoveryProject.projectId, 0, 51);
            const auto zeroDraftLimit = revisions->listCurrentDrafts(discoveryProject.projectId, 0, 0);
            const auto otherDrafts = revisions->listCurrentDrafts(otherProject.projectId);
            if (!allDrafts || allDrafts.value().drafts.size() != 3 || allDrafts.value().projectRowVersion != 4
                || allDrafts.value().drafts[0].revisionId != discoveryIds[2]
                || allDrafts.value().drafts[1].revisionId != discoveryIds[1]
                || allDrafts.value().drafts[2].revisionId != discoveryIds[0]
                || allDrafts.value().nextBeforeRevisionNumber != 0
                || !firstPage || firstPage.value().drafts.size() != 1
                || firstPage.value().drafts.first().revisionNumber != 3 || firstPage.value().nextBeforeRevisionNumber != 3
                || !secondPage || secondPage.value().drafts.size() != 1
                || secondPage.value().drafts.first().revisionNumber != 2 || secondPage.value().nextBeforeRevisionNumber != 2
                || !lastPage || lastPage.value().drafts.size() != 1
                || lastPage.value().drafts.first().revisionNumber != 1 || lastPage.value().nextBeforeRevisionNumber != 0
                || !noPage || !noPage.value().drafts.isEmpty() || noPage.value().nextBeforeRevisionNumber != 0
                || !discoveryBefore || !discoveryBefore.value() || !discoveryAfter
                || !(discoveryAfter.value() == discoveryBefore.value())
                || missingDraftProject || missingDraftProject.error().code != powercommscada::persistence::DbErrorCode::NotFound
                || invalidDraftLimit || invalidDraftLimit.error().code != powercommscada::persistence::DbErrorCode::InvalidData
                || zeroDraftLimit || zeroDraftLimit.error().code != powercommscada::persistence::DbErrorCode::InvalidData
                || !otherDrafts || !otherDrafts.value().drafts.isEmpty()) {
                qCritical() << "MySQL 草稿列表分页、空态、跨工程或只读边界失败";
                return 1;
            }
            const auto publishedDiscoveryBefore = repository->findById(soloProject.projectId);
            const auto currentBase = revisions->findById(nextSoloDraft.revisionId);
            const auto oldBase = revisions->findById(soloDraft.revisionId);
            if (!publishedDiscoveryBefore || !publishedDiscoveryBefore.value()
                || !currentBase || !currentBase.value() || !oldBase || !oldBase.value()) return 1;
            powercommscada::project::ProjectRevision oldBaseCandidate;
            oldBaseCandidate.projectId = soloProject.projectId;
            oldBaseCandidate.revisionId = QStringLiteral("old-list-base-%1")
                .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
            oldBaseCandidate.basedOnRevisionId = soloDraft.revisionId;
            const auto oldBaseDraft = revisions->createDraft(oldBaseCandidate,
                publishedDiscoveryBefore.value()->rowVersion, oldBase.value()->rowVersion);
            auto currentBaseCandidate = oldBaseCandidate;
            currentBaseCandidate.revisionId = QStringLiteral("current-list-base-%1")
                .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
            currentBaseCandidate.basedOnRevisionId = nextSoloDraft.revisionId;
            const auto currentBaseDraft = revisions->createDraft(currentBaseCandidate,
                publishedDiscoveryBefore.value()->rowVersion + 1, currentBase.value()->rowVersion);
            const auto currentDrafts = revisions->listCurrentDrafts(soloProject.projectId);
            const auto publishedDiscoveryAfter = repository->findById(soloProject.projectId);
            const auto corruptList = revisions->listCurrentDrafts(corruptProject.projectId);
            const auto wrongOwnerList = revisions->listCurrentDrafts(wrongOwner.projectId);
            Project disabledDiscovery;
            disabledDiscovery.projectId = QStringLiteral("disabled-list-%1")
                .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
            disabledDiscovery.name = QStringLiteral("禁用工程草稿发现");
            disabledDiscovery.status = ProjectStatus::Disabled;
            const auto disabledCreated = repository->create(disabledDiscovery);
            const auto disabledList = revisions->listCurrentDrafts(disabledDiscovery.projectId);
            if (!oldBaseDraft || !currentBaseDraft || !currentDrafts || currentDrafts.value().drafts.size() != 1
                || currentDrafts.value().activeRevisionId != nextSoloDraft.revisionId
                || currentDrafts.value().drafts.first().revisionId != currentBaseCandidate.revisionId
                || !publishedDiscoveryAfter || !publishedDiscoveryAfter.value()
                || publishedDiscoveryAfter.value()->activeRevisionId != publishedDiscoveryBefore.value()->activeRevisionId
                || publishedDiscoveryAfter.value()->rowVersion != publishedDiscoveryBefore.value()->rowVersion + 2
                || currentDrafts.value().projectRowVersion != publishedDiscoveryAfter.value()->rowVersion
                || corruptList || corruptList.error().code != powercommscada::persistence::DbErrorCode::Conflict
                || wrongOwnerList || wrongOwnerList.error().code != powercommscada::persistence::DbErrorCode::Conflict
                || !disabledCreated || disabledList
                || disabledList.error().code != powercommscada::persistence::DbErrorCode::Conflict) {
                qCritical() << "MySQL 当前发布基线草稿发现、已发布排除或禁用工程保护失败";
                qCritical() << "draft-list diagnostics"
                    << "oldDraft=" << (oldBaseDraft ? QStringLiteral("ok") : oldBaseDraft.error().diagnosticCode)
                    << "currentDraft=" << (currentBaseDraft ? QStringLiteral("ok") : currentBaseDraft.error().diagnosticCode)
                    << "list=" << (currentDrafts ? QStringLiteral("ok") : currentDrafts.error().diagnosticCode)
                    << "count=" << (currentDrafts ? currentDrafts.value().drafts.size() : -1)
                    << "corrupt=" << (corruptList ? QStringLiteral("unexpected-success") : corruptList.error().diagnosticCode)
                    << "owner=" << (wrongOwnerList ? QStringLiteral("unexpected-success") : wrongOwnerList.error().diagnosticCode)
                    << "disabled=" << (disabledList ? QStringLiteral("unexpected-success") : disabledList.error().diagnosticCode);
                return 1;
            }
            qInfo() << "MySQL current-baseline draft discovery, bounded pagination and read-only snapshots ok";
        }
        qInfo() << "MySQL point pagination, typed fields, disabled references and safe detach ok";
        qInfo() << "MySQL draft channel deletion and reference protection ok";
        qInfo() << "MySQL migration, Project, Identity, Authorization, Session and Authentication orchestration semantics ok";
    } else {
        qInfo() << "未授权写入专用测试库，跳过 MySQL 迁移表与命名锁验证";
    }
    return 0;
}
