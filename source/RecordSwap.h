#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

struct RecordSwapFrame {
    bool outgoing = false;
    float height = 0.f;
    float angle = 0.f;
    float discOpacity = 1.f;
    float swing = 0.f;
    float lift = 0.f;
    float hardwareOpacity = 0.f;
    float spindleLift = 0.f;
};

struct RecordSwap {
    static constexpr std::uint64_t dropStartMs = 410;
    static constexpr std::uint64_t dropEndMs = 660;
    static constexpr std::uint64_t durationMs = 1360;
    bool active = false;
    std::uint64_t started = 0;
    RecordSwapFrame first;

    bool Finished(std::uint64_t now) const {
        return active && now - started >= durationMs;
    }

    void Start(std::uint64_t now, RecordSwapFrame visible = {}) {
        active = true;
        started = now;
        first = visible;
    }

    RecordSwapFrame Frame(std::uint64_t now) const {
        if (!active) return {};
        const float time = float(now - started);
        RecordSwapFrame frame;
        frame.hardwareOpacity = Mix(first.hardwareOpacity, 1.f, Ease(time,0.f,100.f)) *
            (1.f-Ease(time,1190.f,float(durationMs)));
        frame.lift = Mix(first.lift, 1.f, Ease(time,0.f,140.f)) *
            (1.f-Ease(time,980.f,1140.f));
        frame.swing = Mix(first.swing, 1.f, Ease(time,120.f,365.f)) *
            (1.f-Ease(time,715.f,980.f));
        frame.spindleLift = Mix(first.spindleLift, 1.f, Ease(time,175.f,380.f));

        frame.outgoing = time < dropStartMs;
        if (frame.outgoing) {
            // Complete the visible disc's seating if another album arrives mid-cycle.
            frame.height = first.height * (1.f-Ease(time,0.f,155.f));
            frame.angle = first.angle * (1.f-Ease(time,0.f,230.f));
        } else {
            const float fall = Unit((time-float(dropStartMs))/float(dropEndMs-dropStartMs));
            frame.height = .28f * (1.f-fall*fall);
            if (time >= dropEndMs && time < dropEndMs + 95) {
                const float rebound = (time-float(dropEndMs))/95.f;
                frame.height = .017f * 4.f * rebound * (1.f-rebound);
            }
            frame.discOpacity = Ease(time,float(dropStartMs),float(dropStartMs+90));
            frame.angle = -.17f * (1.f-Ease(time,470.f,925.f));
        }
        return frame;
    }

private:
    static float Unit(float value) { return std::clamp(value,0.f,1.f); }
    static float Ease(float time, float start, float end) {
        const float t = Unit((time-start)/(end-start));
        return t * t * (3.f - 2.f * t);
    }
    static float Mix(float from,float to,float t) { return from+(to-from)*t; }
};
