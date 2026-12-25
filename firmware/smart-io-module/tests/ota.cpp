#include "../src/ota.h"
#include <cassert>

int main() {
    using ota::UploadWindow;
    constexpr uint32_t start = 0xffff0000u; // cross the millis() rollover
    UploadWindow timeout(start);
    assert(timeout.poll(start + 299999) == UploadWindow::Waiting);
    assert(!timeout.begin(start + 300000));
    assert(timeout.poll(start + 300001) == UploadWindow::Expired);

    UploadWindow update(start);
    assert(update.begin(start + 10));
    assert(!update.begin(start + 11));
    update.finish(false);
    assert(update.begin(start + 299999));
    assert(update.poll(start + 300000) == UploadWindow::Writing);
    update.finish(true);
    assert(update.poll(start + 310000) == UploadWindow::Done);
    assert(!update.begin(start + 310001));

    UploadWindow failed(start);
    assert(failed.begin(start));
    assert(failed.poll(start + 301000) == UploadWindow::Writing);
    failed.finish(false);
    assert(!failed.begin(start + 301001));
    assert(failed.poll(start + 301001) == UploadWindow::Expired);
}
