#pragma once
#include <algorithm>
#include <cmath>

struct CardFlipPose {
    float angle, axis, restAxis;
    float rimMix;
};

struct CardFlip {
    static constexpr float pi = 3.14159265359f;
    static constexpr float duration = .94f;
    bool back = false;
    bool active = false;

    bool Back() const { return back; }

    void Toggle(float x, float y) {
        if (active) return;
        const float radius = std::hypot(x, y);
        launchAxis = radius > .025f ? std::atan2(y, x) : 0.f;
        lever = std::clamp(radius, .12f, 1.4f);
        // The hidden face has a fixed orientation for this whole turn.
        // Pick its mounting angle so the title can finish upright.
        constexpr float sector = pi / 4.f;
        restAxis = std::round(launchAxis / sector) * sector;
        seconds = 0.f;
        active = true;
    }

    void Step(float milliseconds) {
        if (!active) return;
        seconds += std::max(0.f, milliseconds) * .001f;
        if (seconds >= duration) Finish();
    }

    void Finish() {
        if (!active) return;
        back = !back;
        active = false;
    }

    CardFlipPose Pose() const {
        constexpr float settleStart = .77f;
        const float tail = 1.f - Smooth((seconds - settleStart) / (duration - settleStart));
        // Start at peak speed, then let angular damping carry the turn
        // a few degrees past upright before it settles.
        const float startSpeed = 11.7f + lever;
        const float angle = pi + Spring(-pi, startSpeed, seconds, 4.5f, 3.6f) * tail;
        const float alignment = Smooth(angle / .38f);
        const float axis = launchAxis + (restAxis - launchAxis) * alignment;
        return {angle, axis, restAxis, .5f - .5f * std::cos(angle)};
    }

private:
    float seconds = 0.f, launchAxis = 0.f, restAxis = 0.f, lever = 0.f;

    static float Smooth(float t) {
        t = std::clamp(t, 0.f, 1.f);
        return t * t * (3.f - 2.f * t);
    }

    static float Spring(float error, float velocity, float t, float decay, float frequency) {
        const float phase = frequency * t;
        return std::exp(-decay * t) *
            (error * std::cos(phase) + (velocity + decay * error) / frequency * std::sin(phase));
    }
};
