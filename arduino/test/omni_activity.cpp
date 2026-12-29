// From arduino/: c++ -std=c++11 test/omni_activity.cpp -o /tmp/omni-test && /tmp/omni-test
#include "../src/OmniActivity.h"
#include <cassert>

int main() {
    OmniActivity activity;
    using Event = OmniActivity::Event;
    // Fixed frames exercise little-endian carry and nonzero time/distance fields.
    const uint8_t running[] = {2, 0x51, 3, 12, 0, 20, 0, 7, 0, 4, 0, 0xff, 0, 0, 0, 0xb6, 3};
    const uint8_t paused[] = {2, 0x51, 10, 0, 0, 20, 0, 7, 0, 4, 0, 1, 1, 0, 0, 0x4c, 3};
    assert(activity.receive(running, sizeof(running)) == Event::Start);
    assert(activity.receive(paused, sizeof(paused)) == Event::End);
    assert(activity.sessionSteps() == 2);

    uint8_t frame[17] = {0x02, 0x51};
    frame[16] = 0x03;
    auto send = [&](uint8_t status, uint16_t count) {
        frame[2] = status;
        frame[11] = count & 0xff;
        frame[12] = count >> 8;
        frame[15] = 0;
        for (int i = 1; i < 15; ++i) frame[15] ^= frame[i];
        return activity.receive(frame, sizeof(frame));
    };

    assert(send(0x0a, 1234) == Event::Ignore);
    assert(send(0x03, 1234) == Event::Start);
    assert(send(0x03, 1234) == Event::Update);
    assert(activity.sessionSteps() == 0);
    assert(send(0x03, 1290) == Event::Update);
    assert(activity.sessionSteps() == 56);

    // Reject truncated, corrupt, unknown and legacy packets without ending a walk.
    assert(activity.receive(frame, 12) == Event::Ignore);
    frame[11] ^= 1;
    assert(activity.receive(frame, sizeof(frame)) == Event::Ignore);
    assert(send(0xff, 0) == Event::Ignore);
    const uint8_t legacy[] = {0xa1, 0xaa, 0, 1, 0, 0};
    assert(activity.receive(legacy, sizeof(legacy)) == Event::Ignore);

    assert(send(0x0a, 1291) == Event::End);
    assert(activity.sessionSteps() == 57);
    assert(send(0x0a, 1291) == Event::Ignore);
    assert(send(0x03, 1291) == Event::Start);
    assert(send(0x03, 1300) == Event::Update);
    assert(send(0x0a, 0) == Event::End);
    assert(activity.sessionSteps() == 9);
}
