// Pure core of the appearance of a vehicle marked for removal (new
// policy). See vehicle_fade.hpp.
#include "tdur/mod/vehicle_fade.hpp"

#include <algorithm>
#include <cmath>

namespace tdur::mod::vehicle_fade {

Step Advance(const State& state, float now) noexcept {
    // A removal date, or no mark: 0x00926560 handles the opacity itself.
    if (!state.marked || !state.fading || !(state.remove_at < 0.0F))
        return {};
    if (!std::isfinite(now) || !std::isfinite(state.opaque_at) ||
        !std::isfinite(state.duration) || !std::isfinite(state.opacity))
        return {};
    float opacity = 1.0F;
    // A date further than the duration belongs to another clock (the game
    // time went back): 0x00924C10 ends the appearance there too.
    if (state.duration > 0.0F && now < state.opaque_at &&
        state.opaque_at - now <= state.duration + 1.0F)
        opacity = 1.0F - (state.opaque_at - now) / state.duration;
    opacity = std::clamp(std::max(opacity, state.opacity), 0.0F, 1.0F);
    return {true, opacity, opacity >= 1.0F};
}

} // namespace tdur::mod::vehicle_fade
