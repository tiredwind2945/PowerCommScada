#pragma once

#include <QJsonObject>
#include <QJsonArray>
#include <memory>
#include <functional>

namespace powercommscada::app {

// Administrative composition only. Does not start a listener or activate a route.
class LocalForwardControlConfig final {
public:
    enum class Action { TargetRead, TargetSave, TargetRemove, TargetBatch, Read, Stage, Publish, RetryApply, Rollback, Import, Backup, JournalBackup, JournalPreview, JournalRecover };
    struct Result { int status = 503; QString code; QJsonObject body; };
    explicit LocalForwardControlConfig(QString privateDirectory);
    ~LocalForwardControlConfig();
    Result run(Action,const QJsonObject &,qint64 acquisitionGeneration,QByteArrayView acquisitionDigest,
               const QJsonObject &acquisition,const QString &actor,const std::function<bool()> &canCommit);
private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
}
