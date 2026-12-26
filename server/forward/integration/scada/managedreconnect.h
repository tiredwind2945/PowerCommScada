#pragma once
#include <algorithm>

namespace PowerCommForwarder::Scada {
// Keep the ordinary exponential schedule on startup and prolonged failures.
// Only a previously admitted node with a continuous capture gets a bounded
// burst of shorter, staggered waits. A gap cancels the burst for this outage.
class ManagedReconnect final {
public:
    void admitted() { delayMs = 1000; remaining = 10; }

    int nextDelay(bool continuousCapture, int jitterMs) {
        const int ordinary = delayMs;
        delayMs = std::min(ordinary * 2, 30000);
        if (!continuousCapture) remaining = 0;
        if (!remaining) return ordinary;
        --remaining;
        return std::min(ordinary, 2000 + std::clamp(jitterMs, 0, 1000));
    }

private:
    int delayMs = 1000;
    int remaining = 0;
};
}
