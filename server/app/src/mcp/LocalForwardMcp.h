#pragma once

#include <QObject>
#include <memory>

namespace powercommscada::app {
class LocalForwardWorker;

class LocalForwardMcp final : public QObject {
public:
    LocalForwardMcp(LocalForwardWorker &, QString directory, QString instanceId, QString origin);
    ~LocalForwardMcp() override;
    bool start();
private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
}
