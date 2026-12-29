// Appearance of a vehicle marked for removal. No game.
#include "tdur/mod/vehicle_fade.hpp"

#include <cmath>
#include <cstdio>
#include <limits>

namespace {
using namespace tdur::mod::vehicle_fade;

int failures = 0;
#define CHECK(condition)                                                       \
    do {                                                                       \
        if (!(condition)) {                                                    \
            ++failures;                                                        \
            std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #condition);    \
        }                                                                      \
    } while (false)

bool Near(float left, float right) { return std::fabs(left - right) < 0.001F; }

// A police vehicle made at 111.28 s, marked 0.1 s later, opaque at 113.28 s.
constexpr State Stuck{true, true, -1.0F, 113.28F, 2.0F, 0.0F};

void Appears() {
    State state = Stuck;
    float last = 0.0F;
    bool finished = false;
    for (float now = 111.38F; now < 114.0F && !finished; now += 0.011F) {
        const Step step = Advance(state, now);
        CHECK(step.write);
        CHECK(step.opacity >= last && step.opacity <= 1.0F);
        CHECK(step.opacity - last < 0.06F);
        last = state.opacity = step.opacity;
        finished = step.finished;
    }
    CHECK(finished);
    CHECK(Near(last, 1.0F));
    CHECK(Near(Advance(Stuck, 112.28F).opacity, 0.5F));
}

void LeavesOthers() {
    State state = Stuck;
    state.marked = false; // the game updates it itself
    CHECK(!Advance(state, 112.0F).write);
    state = Stuck;
    state.fading = false; // already opaque
    CHECK(!Advance(state, 112.0F).write);
    state = Stuck;
    state.remove_at = 115.0F; // dated removal: the game fades it out
    CHECK(!Advance(state, 112.0F).write);
    state.remove_at = std::numeric_limits<float>::quiet_NaN();
    CHECK(!Advance(state, 112.0F).write);
}

void Bounds() {
    CHECK(Advance(Stuck, 500.0F).finished); // stuck for a long time
    State state = Stuck;
    state.opacity = 0.8F; // never goes back
    CHECK(Near(Advance(state, 111.5F).opacity, 0.8F));
    CHECK(Advance(Stuck, 10.0F).finished); // the game time went back
    state = Stuck;
    state.duration = 0.0F;
    CHECK(Advance(state, 112.0F).finished);
    state.duration = std::numeric_limits<float>::infinity();
    CHECK(!Advance(state, 112.0F).write);
    state = Stuck;
    state.opacity = std::numeric_limits<float>::quiet_NaN();
    CHECK(!Advance(state, 112.0F).write);
    CHECK(!Advance(Stuck, std::numeric_limits<float>::quiet_NaN()).write);
}

void GuardsOutsideProtectedZone() {
    for (const auto& guard : Guards) {
        CHECK(guard.address >= 0x006DD000);
        CHECK(!guard.bytes.empty());
    }
}
} // namespace

int main() {
    Appears();
    LeavesOthers();
    Bounds();
    GuardsOutsideProtectedZone();
    std::printf("vehicle fade: %s\n", failures == 0 ? "ok" : "FAILED");
    return failures == 0 ? 0 : 1;
}
