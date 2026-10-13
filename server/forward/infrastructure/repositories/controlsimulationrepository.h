#pragma once
#include <QJsonObject>
#include <QString>
#include <functional>
namespace PowerCommForwarder::Infrastructure {
// Each call creates, uses and closes its SQLite connection on the calling worker.
// Only explicit isolated simulation uses this ledger; no protocol writes occur.
class ControlSimulationRepository final {
public:
    static QJsonObject execute(const QString &path, const QJsonObject &request,
                              std::function<bool()> authorize = {});
};
}
