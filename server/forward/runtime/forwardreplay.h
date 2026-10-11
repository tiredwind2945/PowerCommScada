#pragma once

#include "../infrastructure/durableforwardqueue.h"
#include <powercomm/app/runtime/projectruntime.h>
#include <QElapsedTimer>
#include <QTimer>

namespace PowerCommForwarder {
class ForwardReplay final : public QObject {
    Q_OBJECT
public:
    ForwardReplay(PowerComm::App::ProjectRuntime *runtime,
                  std::shared_ptr<DurableForwardQueue> queue, QString scope);
    PowerComm::App::AppStatus append(const PowerComm::App::ChannelId &channel,
                                    const PowerComm::App::PublishRequest &request);
    QJsonObject status();
    QString scope() const { return m_scope; }
    DurableForwardQueue::Protection protection() const;
    static QJsonObject encode(const PowerComm::App::PublishRequest &request);
    static bool decode(const QJsonObject &payload, const PowerComm::App::ProjectModel &project,
                       const QString &channel, PowerComm::App::PublishRequest *request);
signals:
    void failed(const QString &channel, const QString &message);
private:
    void pump();
    void finished(const PowerComm::App::RequestOutcome &outcome);
    struct Pending { QString queueId; PowerComm::App::RequestId requestId; };
    PowerComm::App::ProjectRuntime *m_runtime;
    std::shared_ptr<DurableForwardQueue> m_queue;
    QString m_scope;
    QTimer m_timer;
    QElapsedTimer m_clock;
    QHash<QString, Pending> m_pending;
    QHash<QString, QSet<quint64>> m_sessions;
    QHash<QString, quint64> m_generations;
    QHash<QString, qint64> m_retryAfter;
    QSet<QString> m_corrupt;
};
} // namespace PowerCommForwarder
