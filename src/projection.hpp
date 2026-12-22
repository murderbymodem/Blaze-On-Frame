// The headset's view for each eye in place of the game's own lens.
//
// The game keeps a table per view (0x003D9F90 + 256 * view) with the picture's
// size, centre, pixel shape and focal length, and builds its projection from it
// each time it sets a lens (function 0x002119E8). It uses 55 degrees for the
// world and other lenses for the cockpit. A headset needs one lens for all of
// them, usually wider and not centred. Addresses are for the USA release.
#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace ggb {

inline constexpr std::uint32_t kLensTable = 0x003D9F90u;
inline constexpr std::uint32_t kLensCentre = 224u, kLensPixel = 232u, kLensFocal = 240u;  // x and y; x and y; one
inline constexpr std::uint32_t kLensFog = 192u;  // the haze: this / distance, 255 is clear
inline constexpr float kPictureWidth = 640.0f, kPictureHeight = 448.0f;

// Tangents of the angles from straight ahead to the picture's edges, all
// positive when the edge lies on its own side.
struct Lens {
    float left = 0.0f, right = 0.0f, up = 0.0f, down = 0.0f;
    bool active() const { return left + right > 0.0f && up + down > 0.0f; }
};

// The lens to use now. GGB_LENS="left,right,up,down" (degrees) sets one for tests.
// The game cuts its scene off at equal distances from the straight-ahead point,
// so only symmetric lenses work.
inline Lens g_lens = [] {
    Lens lens;
    float l, r, u, d;
    const char *spec = std::getenv("GGB_LENS");
    if (spec && std::sscanf(spec, "%f,%f,%f,%f", &l, &r, &u, &d) == 4) {
        const auto tangent = [](float degrees) { return std::tan(degrees * 3.14159265f / 180.0f); };
        lens = {tangent(l), tangent(r), tangent(u), tangent(d)};
    }
    return lens;
}();

// The game's own lens, in pixels of its 640 x 448 picture.
inline constexpr float kGameFocalX = 614.7f, kGameFocalY = 577.8f;

// The original's gun and instruments frame a view of 55 degrees. How much further
// out they belong to frame the headset's view the same way. 1: as in the original.
// GGB_FRAME sets it for tests.
inline float frame_scale() {
    static const float wanted = [] { const char *s = std::getenv("GGB_FRAME"); return s ? static_cast<float>(std::atof(s)) : 0.0f; }();
    if (!g_lens.active()) return 1.0f;
    return wanted > 0.0f ? wanted : std::fmin(2.4f, std::fmax(1.0f, g_lens.right * kGameFocalX * 2.0f / kPictureWidth));
}
// The same for the texts, the crosshair and the compass. Less, as they must stay
// easy to read without turning the eyes far. GGB_HUD sets it for tests.
inline float hud_scale() {
    static const float wanted = [] { const char *s = std::getenv("GGB_HUD"); return s ? static_cast<float>(std::atof(s)) : 0.0f; }();
    if (!g_lens.active()) return 1.0f;
    return wanted > 0.0f ? wanted : std::fmin(1.4f, frame_scale());
}

// The player's zoom: the game narrows its lens from 55 to 10 degrees (Triangle).
// The headset's lens cannot change, so the world outside comes so many times
// closer instead, straight along the aim and before the head turns: it fills the same
// part of the picture as in the original, the cockpit stays as it is, and looking around
// feels the same as ever. 1: no zoom.
inline float g_zoom = 1.0f;
inline constexpr std::uint32_t kPlayerFov = 0x00489640u, kPlayerCamera = 0x00489648u, kCockpitHidden = 0x00489650u;
inline float zoom_wanted(const std::uint8_t *ram) {
    std::uint32_t camera, hidden;
    float degrees;
    std::memcpy(&camera, ram + kPlayerCamera, 4), std::memcpy(&hidden, ram + kCockpitHidden, 4), std::memcpy(&degrees, ram + kPlayerFov, 4);
    if (!g_lens.active() || camera != 1u || hidden || !(degrees > 5.0f && degrees < 54.99f)) return 1.0f;
    return std::tan(27.5f * 3.14159265f / 180.0f) / std::tan(degrees * 3.14159265f / 360.0f);
}

// The game's blur while zooming lays its last picture over the new one. In a headset that is
// the other eye's, seen from another place. True: leave it out.
inline bool no_blur() { return g_lens.active(); }

// The lens that flat drawings are placed with in a wider picture.
inline float flat_focal_x() { return kGameFocalX / hud_scale(); }
inline float flat_focal_y() { return kGameFocalY / hud_scale(); }

// Right after the game stored a lens for `view`.
inline void after_lens(std::uint8_t *ram, std::uint32_t view) {
    if (!g_lens.active() || view != 0u) return;
    const Lens lens = g_lens;
    const float focal_x = kPictureWidth / (lens.left + lens.right), focal_y = kPictureHeight / (lens.up + lens.down);
    const float centre[2] = {lens.left * focal_x, lens.up * focal_y}, pixel[2] = {1.0f, focal_y / focal_x};
    std::uint8_t *table = ram + kLensTable + view * 256u;
    std::memcpy(table + kLensCentre, centre, sizeof centre);
    std::memcpy(table + kLensPixel, pixel, sizeof pixel);
    std::memcpy(table + kLensFocal, &focal_x, 4);
}

}  // namespace ggb
