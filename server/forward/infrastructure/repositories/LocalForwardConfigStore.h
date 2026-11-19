#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <memory>

namespace PowerCommForwarder {

// Candidate storage for the local-only product. All calls, including destruction,
// must run on the thread that opened the connection.
class LocalForwardConfigStore final {
public:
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
    };
    struct DraftResult {
        Status status = Status::Unavailable;
        Draft draft;
        QString error;
        bool ok() const { return status == Status::Ok; }
    };
    DraftResult saveDraft(const QString &id, const QJsonObject &configuration, qint64 baseGeneration);
    DraftResult readDraft(const QString &id);
    DraftResult claimDraft(const QString &id);
    bool failDraft(const QString &id);
    static bool validDraftId(const QString &id);

    explicit LocalForwardConfigStore(QString directory);
    ~LocalForwardConfigStore();
    LocalForwardConfigStore(const LocalForwardConfigStore &) = delete;
    LocalForwardConfigStore &operator=(const LocalForwardConfigStore &) = delete;

    bool open(QString *error);
    static Result validate(const QJsonObject &configuration);
    Result read();
    Result replace(const QJsonObject &configuration, qint64 expectedGeneration, const QString &draftId = {});

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

} // namespace PowerCommForwarder
