#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QStringList>
#include <memory>

namespace PowerCommForwarder {

// Synchronous, bounded calls commit on a dedicated writer, never a protocol thread.
class DurableForwardQueue final : public QObject {
    Q_OBJECT
public:
    struct Result {
        int status = 200;
        QString code, message;
        QJsonObject data;
        bool ok() const { return code.isEmpty(); }
    };
    struct Protection {
        QString activeScope;
        QStringList inFlightIds;
    };
    struct Limits {
        int maximumRequests = 10000;
        int maximumPerTarget = 2000;
        qint64 maximumBytes = 64 * 1024 * 1024;
    };
    explicit DurableForwardQueue(QObject *parent = nullptr);
    explicit DurableForwardQueue(Limits limits, QObject *parent = nullptr);
    ~DurableForwardQueue() override;
    bool open(const QString &path, QString *error);
    bool append(const QString &scope, const QString &channel, const QJsonObject &payload,
                QString *error);
    QJsonArray heads(const QString &scope);
    bool complete(const QString &scope, const QString &channel, const QString &id,
                  const QString &evidence, QString *error);
    void failed(const QString &id, const QString &message);
    QJsonObject status(const QString &activeScope = {});
    Result scopeIds();
    Result scopes(const QString &activeScope, int offset = 0, int limit = 25);
    Result records(const QString &scope, const QString &after = "0", int limit = 25);
    Result dispositions(int offset = 0, int limit = 25);
    Result dispose(const QString &action, const QString &scope, const QString &channelId,
                   const QString &expectedWatermark, const QString &reason, const QString &trace,
                   const Protection &protection);
signals:
    void changed();
private:
    class Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace PowerCommForwarder
