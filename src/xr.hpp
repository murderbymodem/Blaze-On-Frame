// The headset (OpenXR), as the game's thread sees it. src/xr.cpp has the rest.
#pragma once

#include <cstdint>
#include <string>

namespace ggb::xr {

// What the game draws a pair of pictures for.
struct View {
    float orientation[4];     // the head, as OpenXR gives it (x, y, z, w; Z backward)
    float position[3];        // metres
    float half_eye_distance;  // metres
    float tan_x, tan_y;       // tangents of half the picture's width and height
    double seconds;           // when they are shown, on the headset's clock
};

// A headset is on and shows our pictures.
bool running();
// Its pictures per second.
unsigned rate();
// The game starts a new pair of pictures: waits for its turn and looks where the
// head will be. `pair` counts up from 1. False: no headset (any more).
bool next_pair(std::uint32_t pair, View &view);
// The game draws its cockpit in this pair. Where it does not (game over, scenes seen from
// outside), the controllers are not shown either.
void cockpit_drawn(std::uint32_t pair);
// What the sticks did since the last call, for the log.
std::string input_told();

}  // namespace ggb::xr
