#pragma once
#include <atomic>
#include "network.h"

namespace ota {
// The HTTPS task and the status loop compete for the last instant of
// the upload window. Never restart while an accepted upload is writing.
class UploadWindow {
public:
    enum Phase { Waiting, Writing, Done, Expired };
    explicit UploadWindow(uint32_t start) : opened(start) {}
    Phase poll(uint32_t now) {
        if (uint32_t(now - opened) >= 300000) {
            Phase expected = Waiting;
            phase.compare_exchange_strong(expected, Expired);
        }
        return phase.load();
    }
    bool begin(uint32_t now) {
        if (poll(now) != Waiting) return false;
        Phase expected = Waiting;
        return phase.compare_exchange_strong(expected, Writing);
    }
    void finish(bool success) { phase = success ? Done : Waiting; }
private:
    const uint32_t opened;
    std::atomic<Phase> phase{Waiting};
};

using StatusPoll = void (*)(const network::Status &status);
void bootIfRequested(StatusPoll poll);
bool prepare();
void restartIfPrepared();
}
