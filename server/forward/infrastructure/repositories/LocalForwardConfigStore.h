#pragma once
#include <QList>

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <memory>
#include <functional>
#include <optional>

namespace PowerCommForwarder {

// Candidate storage for the local-only product. All calls, including destruction,
// must run on the thread that opened the connection.
class LocalForwardConfigStore final {
public:
    static constexpr qsizetype MaximumRuntimeConfigurationBytes = 128 * 1024 * 1024;
    static constexpr qsizetype MaximumAcquisitionArchiveBytes = 64 * 1024 * 1024;
    static constexpr qsizetype MaximumConfigurationBytes = MaximumRuntimeConfigurationBytes + MaximumAcquisitionArchiveBytes;
    // Cap the expanded contents of each channel's compact merge baseline.
    static constexpr qsizetype MaximumChannelBaselineBytes = 32 * 1024 * 1024;
    static constexpr qint64 MaximumDraftBytes = 2 * qint64(MaximumConfigurationBytes);
    struct Snapshot {
        QJsonObject configuration;
        QByteArray sha256;
        qint64 generation = 0;
    };
    enum class Status { Ok, Conflict, Invalid, Unavailable };
    struct Result {
        Status status = Status::Unavailable;
        Snapshot snapshot;
        QString error;
        bool ok() const { return status == Status::Ok; }
    };

    struct Draft {
        QString id, state;
        Snapshot candidate;
        qint64 baseGeneration = 0, publishedGeneration = -1;
        bool fromMcp = false;
    };
    struct DraftResult {
        Status status = Status::Unavailable;
        Draft draft;
        QString error;
        bool ok() const { return status == Status::Ok; }
    };
    struct McpGrant {
        qint64 version = 0;
        QString actor;
        bool enabled = false;
    };
    struct McpSave {
        qint64 grantVersion;
        QByteArray sha256;
        QJsonObject receipt;
        QString parentDraftId;
        QByteArray parentSha256;
    };
    std::optional<McpGrant> mcpGrant();
    bool setMcpGrant(bool enabled, const QString &actor);
    std::optional<QJsonObject> mcpReceipt(const QString &id);
    DraftResult saveDraft(const QString &id, const QJsonObject &configuration, qint64 baseGeneration,
                          const McpSave *mcp = nullptr);
    DraftResult readDraft(const QString &id, bool includeConfiguration = true);
    struct DraftListResult {
        Status status = Status::Unavailable;
        QList<Draft> drafts;
        QString error;
        bool ok() const { return status == Status::Ok; }
    };
    DraftListResult listDrafts();
    DraftResult discardDraft(const QString &id, qint64 baseGeneration, const QByteArray &sha256);
    DraftResult claimDraft(const QString &id);
    bool failDraft(const QString &id);
    static bool validDraftId(const QString &id);

    explicit LocalForwardConfigStore(QString directory);
    ~LocalForwardConfigStore();
    LocalForwardConfigStore(const LocalForwardConfigStore &) = delete;
    LocalForwardConfigStore &operator=(const LocalForwardConfigStore &) = delete;

    bool open(QString *error);
    std::optional<bool> withUnconfiguredInstance(const std::function<void()> &action);
    static Result validate(const QJsonObject &configuration);
    Result read();
    Result replace(const QJsonObject &configuration, qint64 expectedGeneration, const QString &draftId = {},
                   bool rebuild = false);

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

} // namespace PowerCommForwarder
