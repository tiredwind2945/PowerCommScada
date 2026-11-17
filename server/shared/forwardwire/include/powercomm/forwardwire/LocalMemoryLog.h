#pragma once
#include <QJsonObject>
namespace PowerComm::ForwardWire {
// Process-local bounded Qt diagnostics. Install only for the local profile.
class LocalMemoryLog final {
public:
    static void install();
    static QJsonObject snapshot();
};
}
