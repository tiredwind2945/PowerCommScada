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

    explicit LocalForwardConfigStore(QString directory);
    ~LocalForwardConfigStore();
    LocalForwardConfigStore(const LocalForwardConfigStore &) = delete;
    LocalForwardConfigStore &operator=(const LocalForwardConfigStore &) = delete;

    bool open(QString *error);
    static Result validate(const QJsonObject &configuration);
    Result read();
    Result replace(const QJsonObject &configuration, qint64 expectedGeneration);

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

} // namespace PowerCommForwarder
