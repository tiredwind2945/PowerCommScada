#pragma once

#include <QByteArray>
#include <QElapsedTimer>
#include <QJsonObject>
#include <QMap>
#include <QObject>
#include <QThreadPool>
#include <QTimer>
#include <functional>
#include <memory>

namespace PowerCommForwarder {

struct PointImportReply {
    int status = 200;
    QJsonObject data;
    QString code;
    QString message;
};

// Parsing owns no runtime or database objects. Completion and preflight run on the application thread.
class PointImportJobs final : public QObject {
public:
    using Preflight = std::function<QString(const QByteArray &)>;
    explicit PointImportJobs(Preflight preflight, QObject *parent = nullptr);
    ~PointImportJobs() override;
    PointImportReply inspect(const QJsonObject &body) const;
    PointImportReply create(const QJsonObject &body, const QString &baseRevision,
                            const QByteArray &baseProject);
    PointImportReply status(const QString &id);
    PointImportReply page(const QString &id, int offset, int limit, bool errors);
    PointImportReply cancel(const QString &id);
    PointImportReply candidate(const QString &id, const QString &expectedRevision,
                               const QString &currentRevision, QByteArray *bytes,
                               QJsonObject *provenance);
    QJsonObject committed(const QString &id, const QString &revision);
    void shutdown();
private:
    struct Task;
    struct Job;
    void collect();
    std::shared_ptr<Job> find(const QString &id);
    QJsonObject describe(const Job &job) const;
    Preflight m_preflight;
    QThreadPool m_pool;
    QTimer m_poll;
    QElapsedTimer m_clock;
    QMap<QString, std::shared_ptr<Job>> m_jobs;
    bool m_stopping = false;
};

} // namespace PowerCommForwarder
