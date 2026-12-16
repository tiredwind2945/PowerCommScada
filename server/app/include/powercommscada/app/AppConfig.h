#pragma once

#include "powercommscada/identity/PasswordPolicy.h"

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>
#include <utility>

namespace powercommscada::app {

/// 服务端启动配置。
///
/// 这里只描述"进程如何启动"。工程、站点、设备、点表等业务配置属于
/// server/project 管理的工程草稿与发布版本（需求文档 §5.3、§12），
/// 不通过本文件下发。
struct AppConfig
{
    /// 配置文件结构版本。取值不匹配时启动失败，不静默降级
    /// （与 REQ-DB-04 对数据库适配的处理原则一致）。
    static constexpr int kSupportedSchemaVersion = 1;

    struct HttpSettings
    {
        /// 默认只监听回环地址。HTTP 入口未完成 TLS、请求限制与鉴权前不对外暴露
        /// （需求文档 §3.2、§17）。
        QString listenAddress = QStringLiteral("127.0.0.1");
        quint16 port = 8000;
    };

    struct IdentitySettings
    {
        struct MySqlSettings
        {
            QString host = QStringLiteral("127.0.0.1");
            quint16 port = 3306;
            QString databaseName;
            QString username;
            QString passwordSecretRef;
            bool allowEmptyPassword = false;
            QString connectOptions = QStringLiteral(
                "MYSQL_OPT_CONNECT_TIMEOUT=5;MYSQL_OPT_READ_TIMEOUT=5;MYSQL_OPT_WRITE_TIMEOUT=5");
            // Keep the difference between omitted configuration and an
            // explicitly supplied value (including an empty string).
            bool connectOptionsExplicit = false;
            void setConnectOptions(QString value) {
                connectOptions = std::move(value);
                connectOptionsExplicit = true;
            }
        };

        bool enabled = false;
        /// 安装引导必须显式开启并通过 SecretRef 提供一次性口令。
        /// 已存在 admin 时绝不重建或重置该账号。
        bool bootstrapDefaultAdministrator = false;
        QString bootstrapInitialPasswordSecretRef;
        powercommscada::identity::PasswordPolicy passwordPolicy;
        MySqlSettings mysql;
        /// 浏览器写请求允许的精确 Origin。生产使用 https；单脚本局域网预览可显式启用私网 http。
        QStringList allowedOrigins;
        /// 稳定 pepperRef -> 部署 SecretRef；键会写入摘要记录，值不会写入数据库。
        QHash<QString, QString> passwordPepperSecretRefs;
        qsizetype authenticationQueueCapacity = 64;
        int passwordWorkerCount = 2;
        qsizetype passwordMaximumInFlight = 8;
    };

    struct ForwardIngressSettings
    {
        struct Registration
        {
            QByteArray certificateSha256;
            QString nodeId;
            QString machineIdentityId;
            QStringList projectIds;
        };

        bool enabled = false;
        QString listenAddress = QStringLiteral("127.0.0.1");
        quint16 port = 9443;
        bool partitionedPublication = false;
        QString nodeTrustMode = QStringLiteral("static_v1");
        QString serverCertificatePath;
        QString serverPrivateKeyPath;
        QString caCertificatePath;
        QList<Registration> registrations;
    };

    int schemaVersion = kSupportedSchemaVersion;
    /// Optional, operator-provisioned fixed business. Constrains backend and Web
    /// composition as well as engineering setup; never grants permissions.
    QString businessPresentation;
    // Trusted deployment-only mode: authentication and recovery status only.
    struct RecoveryReviewSettings { QString generationId, requestId; } recoveryReview;
    struct BusinessSelectionSettings { QString directory, instanceId; } businessSelection;
    struct InstanceControlSettings {
        QString directory, instanceId, version;
        bool projectRebuild = false;
    } instanceControl;
    // Optional explicit persistent delivery copies; absence retains legacy memory mode.
    struct AuditArchiveReadSettings {QString manifestFile;QByteArray manifestSha256;} auditArchiveRead;
    struct AuditJournalSettings { QString directory,instanceId; quint64 maximumBytes=64*1024*1024; } auditJournal;
    // Optional isolated loopback-only trial. No setting means no simulated target.
    struct PatrolUdpSimulationSettings { QString projectId; QString nodeId; quint16 remotePort = 9300; bool simulatedInputDeclared = false; } patrolUdpSimulation;
    struct AuxiliaryPatrolSettings {
        struct Mapping {
            QString equipmentId;
            quint16 station = 0, monitor = 0;
            bool analog = false;
            QString ruleId, pointId, bindingId, limit;
        };
        QString projectId, reverseDirectory;
        quint16 udpPort = 0;
        QList<Mapping> mappings;
    } auxiliaryPatrol;
    HttpSettings http;
    IdentitySettings identity;
    ForwardIngressSettings forwardIngress;
    struct CadConversionSettings {
        bool enabled=false;
        QString converterPath;
        QString xvfbRunPath;
        QString bubblewrapPath;
    } cadConversion;
    struct PdfImportSettings {
        bool enabled=false;
        QString pythonEnvironmentPath,workerPath,bubblewrapPath;
    } pdfImport;
    // Both control paths default off; protocol execution requires its own explicit opt-in.
    bool controlEnabled = false;
    bool protocolControlEnabled = false;
    bool automaticProtocolControlEnabled = false;
    bool typedProtocolControlEnabled = false;
    bool managedDirectEnabled = false;
    bool protocolControlReleaseEnabled = false;

    /// 默认配置路径：可执行文件同目录下的 server.json。
    static QString defaultPath();
};

/// 配置加载结果。加载失败时不返回"半成品配置"，调用方必须显式检查 ok()。
struct AppConfigLoadResult
{
    AppConfig config;
    QStringList errors;

    bool ok() const { return errors.isEmpty(); }
};

/// 从 JSON 文件加载启动配置。
///
/// 文件不存在、JSON 非法、schemaVersion 缺失或不匹配、字段类型错误、
/// 端口越界、监听地址无法解析，均记为错误。
AppConfigLoadResult loadAppConfig(const QString &path);

}  // namespace powercommscada::app
