// Draws the headset's two controllers as part of the cockpit's display: the same red
// light in front of the scene as its lines and ladders, and more of it where pressed.
// The left half of the picture is the left controller, the right half the right one.
//
// Plain arithmetic on a picture in memory, without a graphics chip. Only the part
// that changed is drawn again, so it costs next to nothing while playing.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace ggb {

// What the player's hands do. The layout is the Steam Frame's.
struct Controllers {
    enum Button { kUp, kRight, kDown, kLeft, kView, kLeftStick, kLeftBumper, kA, kB, kX, kY, kMenu, kRightStick, kRightBumper, kButtons };
    std::array<bool, kButtons> pressed{};
    std::array<float, 2> trigger{};                // left and right, 0 to 1
    std::array<std::array<float, 2>, 2> stick{};   // left and right: x to the right, y up, -1 to 1
    bool operator==(const Controllers &) const = default;
};

class ControllerPanel {
public:
    static constexpr int kWidth = 768, kHeight = 384;

    // Brings the picture up to date. True: something in it changed.
    bool update(Controllers now) {
        // steps finer than anyone can see are not worth a new picture
        for (float &t : now.trigger) t = std::round(std::clamp(t, 0.0f, 1.0f) * 32) / 32;
        for (auto &s : now.stick)
            for (float &v : s) v = std::round(std::clamp(v, -1.0f, 1.0f) * 24) / 24;
        if (!pixels_.empty() && now == shown_) return false;
        const Controllers before = shown_;
        shown_ = now;
        if (pixels_.empty()) {
            pixels_.assign(static_cast<std::size_t>(kWidth) * kHeight * 4, 0);
            paint({0, 0, kWidth, kHeight});
            return true;
        }
        for (int b = 0; b < Controllers::kButtons; ++b)
            if (now.pressed[b] != before.pressed[b]) paint(area(b));
        for (int hand = 0; hand < 2; ++hand) {
            if (now.trigger[hand] != before.trigger[hand]) paint(around(centre(hand), kTriggerOut + 14, true));
            if (now.stick[hand] != before.stick[hand]) paint(area(hand ? Controllers::kRightStick : Controllers::kLeftStick));
        }
        return true;
    }

    // kWidth x kHeight pixels: red, green, blue, opacity. The colours are coded for a
    // screen (sRGB) and already multiplied by the opacity, as OpenXR expects.
    const std::vector<std::uint8_t> &pixels() const { return pixels_; }

private:
    struct Point { float x, y; };
    struct Box { int left, top, right, bottom; };
    struct Light { float r, g, b, a; };  // what it adds (not coded: 1 is white), and how much it covers
    struct Pixel { float r = 0, g = 0, b = 0, a = 0; };

    // The game draws its display as light on top of the scene, in screen values from 0 to 255:
    // the frame's thin lines are scene + (108, 18, 36), the ladders 0.8 * scene + (122, 21, 40).
    // A headset adds up real light instead. These come closest over the game's skies and sand.
    static constexpr Light kFrame{0.42f, 0.030f, 0.065f, 0}, kLadder{0.46f, 0.015f, 0.055f, 0.2f};
    static constexpr Light kLit{0.90f, 0.050f, 0.085f, 0.5f}, kGlow{0.55f, 0.030f, 0.055f, 0}, kDark{0.01f, 0.001f, 0.002f, 1};
    static constexpr float kThin = 2.8f, kBold = 3.6f, kHead = 92, kBumperIn = 101, kBumperOut = 111, kTriggerIn = 119, kTriggerOut = 135, kReach = 0.86f;  // the last: half the arcs' angle
    static constexpr float kButtonSize = 13, kStickSize = 24, kStickWay = 9;

    static Point centre(int hand) { return {hand ? 576.0f : 192.0f, 158}; }
    // Sideways positions are given for the right hand and mirrored for the left.
    static Point at(int hand, float x, float y) { return {centre(hand).x + (hand ? x : -x), centre(hand).y + y}; }
    static Point stick_place(int hand) { return at(hand, -38, 16); }
    static Point cluster(int hand) { return at(hand, 34, -14); }

    static Point place(int button) {
        constexpr float d = 25;
        const Point left = cluster(0), right = cluster(1);
        switch (button) {
        case Controllers::kUp: return {left.x, left.y - d + 3};
        case Controllers::kDown: return {left.x, left.y + d - 3};
        case Controllers::kLeft: return {left.x - d + 3, left.y};
        case Controllers::kRight: return {left.x + d - 3, left.y};
        case Controllers::kY: return {right.x, right.y - d};
        case Controllers::kA: return {right.x, right.y + d};
        case Controllers::kX: return {right.x - d, right.y};
        case Controllers::kB: return {right.x + d, right.y};
        case Controllers::kView: return at(0, -14, -52);
        case Controllers::kMenu: return at(1, -14, -52);
        case Controllers::kLeftStick: return stick_place(0);
        case Controllers::kRightStick: return stick_place(1);
        case Controllers::kLeftBumper: return centre(0);
        default: return centre(1);
        }
    }
    static Box around(Point p, float reach, bool upper_half = false) {
        return {std::max(0, static_cast<int>(p.x - reach)), std::max(0, static_cast<int>(p.y - reach)),
                std::min(kWidth, static_cast<int>(p.x + reach) + 1), std::min(kHeight, static_cast<int>(upper_half ? p.y - 40 : p.y + reach) + 1)};
    }
    static Box area(int button) {
        if (button == Controllers::kLeftBumper || button == Controllers::kRightBumper) return around(place(button), kTriggerOut + 14, true);
        if (button == Controllers::kLeftStick || button == Controllers::kRightStick) return around(place(button), kStickSize + kStickWay + 14);
        return around(place(button), 32);
    }

    // --- distances to shapes: below 0 is inside

    static float circle(Point p, Point c, float r) { return std::hypot(p.x - c.x, p.y - c.y) - r; }
    static float box(Point p, Point c, float w, float h, float round) {
        const float x = std::fabs(p.x - c.x) - w + round, y = std::fabs(p.y - c.y) - h + round;
        return std::hypot(std::max(x, 0.0f), std::max(y, 0.0f)) + std::min(std::max(x, y), 0.0f) - round;
    }
    static float line(Point p, Point a, Point b) {
        const float x = b.x - a.x, y = b.y - a.y;
        const float t = std::clamp(((p.x - a.x) * x + (p.y - a.y) * y) / (x * x + y * y), 0.0f, 1.0f);
        return std::hypot(p.x - a.x - t * x, p.y - a.y - t * y);
    }
    // A piece of a ring from angle `from` to `to`, clockwise from the top.
    static float arc(Point p, Point c, float in, float out, float from, float to) {
        const float middle = (from + to) / 2, half = (to - from) / 2;
        const float dx = p.x - c.x, dy = c.y - p.y, r = std::hypot(dx, dy);
        const float turn = std::fabs(std::atan2(dx, dy) - middle) - half;
        const float across = std::fabs(r - (in + out) / 2) - (out - in) / 2;
        const float along = turn * r;
        return std::hypot(std::max(across, 0.0f), std::max(along, 0.0f)) + std::min(std::max(across, along), 0.0f);
    }
    // The grip below the head; its lower end fades out.
    static float grip(Point p, int hand) {
        const Point c = centre(hand);
        const float x = (hand ? p.x - c.x : c.x - p.x) - 30 - (p.y - c.y) * -0.03f, y = p.y - c.y;
        const float w = 48 - (y - 60) * 0.045f;
        return std::max(std::fabs(x) - w, std::max(20 - y, y - 400));
    }
    static float body(Point p, int hand) {
        const float a = circle(p, centre(hand), kHead), b = grip(p, hand), k = 14;  // joined softly
        const float h = std::max(k - std::fabs(a - b), 0.0f) / k;
        return std::min(a, b) - h * h * k / 4;
    }

    // --- light on the picture

    static void lay(Pixel &under, Light l, float amount) {
        const float rest = 1 - l.a * amount;
        under = {l.r * amount + under.r * rest, l.g * amount + under.g * rest, l.b * amount + under.b * rest, l.a * amount + under.a * rest};
    }
    static float inside(float d) { return std::clamp(0.5f - d, 0.0f, 1.0f); }
    static float stroke(float d, float width) { return inside(std::fabs(d) - width / 2); }
    // The soft dark edge the ladders have.
    static float shade(float d) { return 0.16f * std::clamp(1 - (d - 1.2f) / 3, 0.0f, 1.0f); }
    static float glow(float d) {
        const float near = std::clamp(1 - d / 11, 0.0f, 1.0f);
        return 0.45f * near * near;
    }

    // A control: its outline, or full of light when it is pressed.
    static void control(Pixel &pixel, float d, bool lit, float strength = 1) {
        if (d > 12) return;
        lay(pixel, kDark, shade(std::fabs(d)) * strength);
        if (lit) lay(pixel, kGlow, glow(std::max(d, 0.0f))), lay(pixel, kLit, inside(d));
        else lay(pixel, kLadder, stroke(d, kBold) * strength);
    }

    static float letter(Point p, int button) {
        const Point c = place(button);
        const Point q{p.x - c.x, p.y - c.y};
        constexpr float w = 4, h = 5.5f;
        switch (button) {
        case Controllers::kA: return std::min({line(q, {-w, h}, {0, -h}), line(q, {w, h}, {0, -h}), line(q, {-2.4f, 2}, {2.4f, 2})});
        case Controllers::kB: return std::min({line(q, {-3, -h}, {-3, h}), line(q, {-3, -h}, {2, -h}), line(q, {-3, 0}, {2.4f, 0}), line(q, {-3, h}, {2, h}),
                                               line(q, {2, -h}, {3, -2.8f}), line(q, {3, -2.8f}, {2.4f, 0}), line(q, {2.4f, 0}, {3.6f, 2.8f}), line(q, {3.6f, 2.8f}, {2, h})});
        case Controllers::kX: return std::min(line(q, {-w, -h}, {w, h}), line(q, {w, -h}, {-w, h}));
        default: return std::min({line(q, {-w, -h}, {0, 0}), line(q, {w, -h}, {0, 0}), line(q, {0, 0}, {0, h})});
        }
    }

    Pixel look(Point p) const {
        using C = Controllers;
        Pixel pixel;
        const int hand = p.x > kWidth / 2.0f;
        const Point c = centre(hand);
        const float fade = std::clamp((static_cast<float>(kHeight) - 14 - p.y) / 90, 0.0f, 1.0f);
        const float around_body = body(p, hand);
        lay(pixel, kFrame, 0.05f * inside(around_body) * fade);
        lay(pixel, kFrame, stroke(around_body, kThin) * fade);
        const float from_centre = std::hypot(p.x - c.x, p.y - c.y);
        if (p.y < c.y && from_centre > kBumperIn - 13) {
            control(pixel, arc(p, c, kBumperIn, kBumperOut, -kReach, kReach), shown_.pressed[hand ? C::kRightBumper : C::kLeftBumper]);
            // the trigger fills up from the outer end, like a gauge
            const float all = arc(p, c, kTriggerIn, kTriggerOut, -kReach, kReach), pulled = shown_.trigger[hand];
            control(pixel, all, false);
            if (pulled > 0) {
                const float way = 2 * (kReach - 0.03f) * pulled, end = kReach - 0.03f;
                const float d = hand ? arc(p, c, kTriggerIn + 3, kTriggerOut - 3, end - way, end) : arc(p, c, kTriggerIn + 3, kTriggerOut - 3, -end, way - end);
                lay(pixel, kGlow, glow(std::max(d, 0.0f)) * pulled);
                lay(pixel, kLit, inside(d));
            }
        }
        if (around_body > 0) return pixel;
        const Point group = cluster(hand);
        if (std::hypot(p.x - group.x, p.y - group.y) > 52) {
            // nothing of the four buttons is near
        } else if (hand) {
            for (const int b : {C::kA, C::kB, C::kX, C::kY}) {
                const float d = circle(p, place(b), kButtonSize - 1);
                control(pixel, d, shown_.pressed[b]);
                if (d < 0) lay(pixel, shown_.pressed[b] ? kDark : kLadder, 0.8f * inside(letter(p, b) - 0.9f));
            }
        } else {
            const Point m = group;
            const float cross = std::min(box(p, m, 11, 34, 3), box(p, m, 34, 11, 3));
            control(pixel, cross, false);
            for (const int b : {C::kUp, C::kRight, C::kDown, C::kLeft})
                if (shown_.pressed[b]) {
                    const Point b_at = place(b);
                    const bool upright = b == C::kUp || b == C::kDown;
                    control(pixel, box(p, b_at, upright ? 8.0f : 9.5f, upright ? 9.5f : 8.0f, 2), true);
                }
        }
        control(pixel, box(p, place(hand ? C::kMenu : C::kView), 10, 4, 4), shown_.pressed[hand ? C::kMenu : C::kView]);
        // the stick: its ring stays, its cap moves
        const Point s = stick_place(hand);
        if (std::hypot(p.x - s.x, p.y - s.y) > kStickSize + kStickWay + 13) return pixel;
        control(pixel, circle(p, s, kStickSize + 4), false, 0.7f);
        const auto &way = shown_.stick[hand];
        const float far = std::max(1.0f, std::hypot(way[0], way[1]));
        const Point cap{s.x + way[0] / far * kStickWay, s.y - way[1] / far * kStickWay};
        const float d = circle(p, cap, kStickSize - 5);
        const bool moved = std::hypot(way[0], way[1]) > 0.15f, down = shown_.pressed[hand ? C::kRightStick : C::kLeftStick];
        control(pixel, d, down);
        if (moved && !down) lay(pixel, kGlow, glow(std::fabs(d))), lay(pixel, kLit, stroke(d, kThin + 0.8f));
        return pixel;
    }

    void paint(Box where) {
        for (int y = where.top; y < where.bottom; ++y)
            for (int x = where.left; x < where.right; ++x) {
                Pixel p = look({static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f});
                if (std::max({p.a, p.r, p.g, p.b}) < 0.5f / 255) p = {};
                std::uint8_t *to = &pixels_[(static_cast<std::size_t>(y) * kWidth + static_cast<std::size_t>(x)) * 4];
                to[0] = coded(p.r), to[1] = coded(p.g), to[2] = coded(p.b);
                to[3] = static_cast<std::uint8_t>(std::lround(std::clamp(p.a, 0.0f, 1.0f) * 255));
            }
    }
    static std::uint8_t coded(float light) {
        static const auto table = [] {
            std::array<std::uint8_t, 4097> t{};
            for (int i = 0; i <= 4096; ++i) {
                const float v = static_cast<float>(i) / 4096;
                t[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(std::lround(255 * (v <= 0.0031308f ? 12.92f * v : 1.055f * std::pow(v, 1 / 2.4f) - 0.055f)));
            }
            return t;
        }();
        return table[static_cast<std::size_t>(std::clamp(light, 0.0f, 1.0f) * 4096)];
    }

    std::vector<std::uint8_t> pixels_;
    Controllers shown_;
};

}  // namespace ggb
