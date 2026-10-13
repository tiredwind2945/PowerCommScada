#pragma once
#include "powercommscada/control/Control.h"
#include <QMutex>
#include <QMutexLocker>
#include <QQueue>
namespace powercommscada::app {
// Signals fan out to every in-flight dispatch on a node. Only the exact command
// may consume a challenge; another worker's permissions never authorize it.
class ControlAuthorizationQueue final {
public:
    enum class Admission { Unrelated, Accepted, Overloaded };
    Admission enqueue(const control::ControlCommand &command,const QJsonObject &request) {
        if(request.value("commandId").toString()!=command.commandId
            ||request.value("projectId").toString()!=command.projectId
            ||request.value("requestSha256").toString()!=QString::fromLatin1(command.requestSha256)
            ||request.value("nodeId").toString()!=command.target.nodeId
            ||request.value("sessionEpoch").toString()!=QString::number(command.executionGeneration))return Admission::Unrelated;
        QMutexLocker lock(&m_mutex);if(m_queue.size()>=2)return Admission::Overloaded;
        m_queue.enqueue(request);return Admission::Accepted;
    }
    QJsonObject take(){QMutexLocker lock(&m_mutex);return m_queue.isEmpty()?QJsonObject{}:m_queue.dequeue();}
private:
    QMutex m_mutex;
    QQueue<QJsonObject> m_queue;
};
}
