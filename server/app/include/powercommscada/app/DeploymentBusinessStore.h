#pragma once

#include <QString>

namespace powercommscada::app {

// Read the fixed business from an existing installation's private state files.
class DeploymentBusinessStore {
public:
    enum class Status { Ok, Unavailable };
    struct Result {
        Status status = Status::Unavailable;
        QString business;
        quint64 version = 0;
    };
    DeploymentBusinessStore(QString directory, QString instanceId);
    Result read() const;
private:
    QString m_directory;
    QString m_instanceId;
};
}
