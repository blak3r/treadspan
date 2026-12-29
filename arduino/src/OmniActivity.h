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

        const uint16_t count = data[11] | (data[12] << 8);
        if (!active) {
            if (!running) return Event::Ignore;
            active = true;
            previous = count;
            steps = 0;
            return Event::Start;
        }

        // Include any last step reported in the transition to pause.
        if (count >= previous) steps += count - previous;
        previous = count;
        if (!running) {
            active = false;
            return Event::End;
        }
        return Event::Update;
    }

    uint32_t sessionSteps() const { return steps; }

  private:
    bool active = false;
    uint16_t previous = 0;
    uint32_t steps = 0;
};
