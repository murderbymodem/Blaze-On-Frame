// The headset's controllers (OpenXR), for src/xr.cpp.
#pragma once

#include <openxr/openxr.h>

#include "controller_panel.hpp"
#include "headset_pad.hpp"

namespace ggb::xr {

// Valve's extension for the Steam Frame's controllers; other headsets do not have it.
inline constexpr const char *kFrameControllers = "XR_VALVE_frame_controller_interaction";

// Tells the runtime what the game's buttons are and where they lie. Before input_start.
bool input_create(XrInstance instance, bool frame_controllers);
// Once per session, right after it was made.
void input_start(XrSession session);
void input_stop();

// From any thread, between input_start and input_stop; does nothing at other times.
bool input_read(headset_pad::State &state, bool &recentre);
void input_rumble(double strong, bool weak);
// What the player presses right now, for the picture of the controllers.
Controllers input_shown();

}  // namespace ggb::xr
