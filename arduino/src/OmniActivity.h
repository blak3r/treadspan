#pragma once

#include <stddef.h>
#include <stdint.h>

// TR1200Pro Omni streams activity on FFF1. Unlike the A1 query protocol,
// its step counter can span multiple walks, including pauses and resumes.
class OmniActivity {
  public:
    enum class Event { Ignore, Start, Update, End };

    Event receive(const uint8_t* data, size_t length) {
        if (length != 17 || data[0] != 0x02 || data[1] != 0x51 || data[16] != 0x03) {
            return Event::Ignore;
        }
        uint8_t checksum = 0;
        for (size_t i = 1; i < 15; ++i) checksum ^= data[i];
        if (checksum != data[15]) return Event::Ignore;

        const bool running = data[2] == 0x03;
        const bool paused = data[2] == 0x0a;
        if (!running && !paused) return Event::Ignore;

        // The hub interleaves current and delayed frames, including old
        // running/paused transitions. Order them by the console's elapsed seconds.
        const uint16_t elapsed = data[5] | (data[6] << 8);
        const uint16_t count = data[11] | (data[12] << 8);
        if (elapsed < lastElapsed) {
            // A fresh workout can reset both cumulative counters.
            if (active || !running || elapsed > 1 || count != 0) return Event::Ignore;
            havePause = false;
        }
        const bool sameSecond = elapsed == lastElapsed;
        lastElapsed = elapsed;
        if (!active) {
            if (paused) {
                previous = count;
                havePause = true;
                return Event::Ignore;
            }
            // A buffered running frame at the pause timestamp isn't a resume.
            if (havePause && sameSecond && count <= previous) return Event::Ignore;
            active = true;
            steps = havePause && count > previous ? count - previous : 0;
            previous = count;
            havePause = false;
            return Event::Start;
        }

        // An older, checksum-valid frame can arrive between two current frames.
        // Keep the high-water mark until pause, including any final step.
        if (count > previous) {
            steps += count - previous;
            previous = count;
        }
        if (!running) {
            active = false;
            havePause = true;
            previous = count;
            return Event::End;
        }
        return Event::Update;
    }

    uint32_t sessionSteps() const { return steps; }

  private:
    bool active = false;
    bool havePause = false;
    uint16_t lastElapsed = 0;
    uint16_t previous = 0;
    uint32_t steps = 0;
};
