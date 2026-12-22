// Free look: turns the pilot's view without turning the mech or its guns.
//
// - The view matrix gets the head's rotation (after_view_matrix).
// - Everything that belongs to the cockpit stays with the mech, as in the original:
//   the compass, the texts, the crosshair and the marks on enemies. The renderer
//   turns flat drawings with the head (ggb_overlay.hpp).
//
// The gameplay overlay (GRIFFON.BIN) builds each camera's view matrix once per
// frame in the function that ends at 0x0042DD30:
//     translate(-camera) * rotate Y * rotate X * rotate Z
// and stores it at 0x00451A40 + 64 * camera. Points are row vectors with X to
// the right, Y up and Z forward, so multiplying on the right adds a rotation in
// the camera's own space: the head turning inside the cockpit. The game's aim
// lives elsewhere and is not touched. Addresses are for the USA release.
#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "head.hpp"
#include "projection.hpp"

namespace ggb {

inline constexpr std::uint32_t kViewMatrices = 0x00451A40u;
inline constexpr std::uint32_t kCameraIndexOffset = 180u;  // in the camera object
inline constexpr std::uint32_t kCameraSlots = 8u;

inline constexpr std::uint32_t kSpriteSize = 64u, kSpriteCount = 128u;

// The world as seen through a zoom.
inline Matrix closer(Matrix m, float zoom) {
    for (int i = 2; i < 16; i += 4) m.m[i] /= zoom;
    return m;
}

// Called right after the game stored a view matrix. `ram` is the PS2's memory,
// `camera` the address of the game's camera object.
inline void after_view_matrix(std::uint8_t *ram, std::uint32_t ram_size, std::uint32_t camera) {
    const HeadPose pose = g_head;
    camera &= 0x1FFFFFFFu;
    if ((!pose.active && !g_lens.active()) || camera + kCameraIndexOffset + 4u > ram_size) return;
    std::uint32_t slot;
    std::memcpy(&slot, ram + camera + kCameraIndexOffset, 4);
    if (slot >= kCameraSlots) return;
    Matrix view;
    std::memcpy(&view, ram + kViewMatrices + slot * 64u, sizeof view);
    Matrix to_head = pose.active ? pose.matrix : kIdentity;
    if (slot == 0u) to_head = closer(kIdentity, zoom_wanted(ram)) * to_head;
    view = view * to_head;
    std::memcpy(ram + kViewMatrices + slot * 64u, &view, sizeof view);
    if (slot == 0u) g_view_pose = to_head;
}

// The game keeps its lists of flat drawings from picture to picture, so every
// change to them is undone after drawing.
class ListChanges {
public:
    std::uint8_t *change(std::uint8_t *ram, std::uint32_t at, std::uint32_t size) {
        Saved s{ram + at, size, {}};
        std::memcpy(s.bytes, s.at, size);
        saved_.push_back(s);
        return s.at;
    }
    void undo() {
        for (const Saved &s : saved_) std::memcpy(s.at, s.bytes, s.size);
        saved_.clear();
    }

private:
    struct Saved {
        std::uint8_t *at;
        std::uint32_t size;
        std::uint8_t bytes[kSpriteSize];
    };
    std::vector<Saved> saved_;
};

inline ListChanges g_changes;

inline bool used(const std::uint8_t *entry) {
    std::uint32_t kind;
    std::memcpy(&kind, entry, 4);
    return kind != 0u;
}
template <typename F> void change_point(std::uint8_t *at, F &&f) {
    std::int16_t xy[2];
    std::memcpy(xy, at, 4);
    f(xy);
    std::memcpy(at, xy, 4);
}

// The marks on enemies (sprites and lines) were placed in the picture during the
// last step, with the lens and the head's place of then. Puts them where flat
// drawings belong, as seen from straight ahead. `lists` holds the two lists' addresses.
inline void before_marks(std::uint8_t *ram, std::uint32_t view, std::uint32_t lists) {
    if (!g_lens.active() || view != 0u) return;
    const Matrix turn = inverse(g_view_pose);
    const float focal_x = kPictureWidth / (g_lens.left + g_lens.right), focal_y = kPictureHeight / (g_lens.up + g_lens.down);
    // False: more than 70 degrees off the aim, or behind.
    const auto place = [&](std::int16_t *xy) {
        const float x = (static_cast<float>(xy[0]) - 320.0f) / focal_x, y = (224.0f - static_cast<float>(xy[1])) / focal_y;
        const float to[3] = {x * turn.m[0] + y * turn.m[4] + turn.m[8], x * turn.m[1] + y * turn.m[5] + turn.m[9], x * turn.m[2] + y * turn.m[6] + turn.m[10]};
        const float ahead = to[2] / g_zoom, right = to[0] / ahead, up = to[1] / ahead;
        if (ahead <= 0.0f || std::fabs(right) > 2.75f || std::fabs(up) > 2.75f) return false;
        xy[0] = static_cast<std::int16_t>(320 + std::lround(right * flat_focal_x()));
        xy[1] = static_cast<std::int16_t>(224 - std::lround(up * flat_focal_y()));
        return true;
    };
    constexpr std::int16_t kNowhere[2] = {9000, 9000};
    constexpr struct { std::uint32_t pointer, size, points, first, step; } kLists[2] = {{0u, 64u, 4u, 24u, 12u}, {24u, 32u, 2u, 12u, 8u}};
    for (const auto &kind : kLists) {
        std::uint32_t at;
        std::memcpy(&at, ram + ((lists - 24u + kind.pointer) & 0x01FFFFFFu), 4);
        at &= 0x01FFFFFFu;
        for (std::uint32_t i = 0; i < kSpriteCount && used(ram + at); ++i, at += kind.size) {
            std::uint8_t *entry = g_changes.change(ram, at, kind.size);
            bool whole = true;
            for (std::uint32_t c = 0; c < kind.points; ++c) change_point(entry + kind.first + kind.step * c, [&](std::int16_t *xy) { whole = place(xy) && whole; });
            for (std::uint32_t c = 0; !whole && c < kind.points; ++c) std::memcpy(entry + kind.first + kind.step * c, kNowhere, sizeof kNowhere);
        }
    }
}
inline void after_marks() { g_changes.undo(); }

}  // namespace ggb
