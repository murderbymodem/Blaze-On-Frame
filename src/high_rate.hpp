// More pictures per second than the game was made for, at the original speed.
//
// Gungriffon Blaze moves its world one step per picture, 60 times a second, and
// counts most things in whole steps. So the world keeps its 60 steps, and the
// mission loop runs once per headset picture (72 a second). Some of those runs
// are "extra": the game draws, but its world stands still.
//
// The mission loop (GRIFFON.BIN, 0x003FD870) draws the world first and moves it
// afterwards. It already has a way to draw without moving: its pause flag. An
// extra run sets that flag, without the pause menu.
//
// To make motion even, every picture shows a moment between the last two steps.
// All objects are drawn from matrices in camera space (0x0020FD58), which are
// blended just before they are used and put back afterwards.
// Addresses are for the USA release.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <unordered_map>
#include <utility>
#include <vector>

#include "head.hpp"
#include "projection.hpp"
#include "xr.hpp"
#include "ps2/memory.hpp"
#include "ps2/system.hpp"

namespace ggb {

inline constexpr std::uint32_t kPauseFlag = 0x004885C0u;
inline constexpr std::uint32_t kStepCounter = 0x004886F4u;  // counts even while paused
inline constexpr std::uint32_t kPads = 0x00482C30u, kPadSize = 50u, kPadCount = 2u;
inline constexpr std::uint32_t kPadPressed = 4u, kPadRepeat = 6u;
inline constexpr std::uint32_t kSpareMatrix = 0x00451A40u + 6 * 64u;  // of a camera that missions do not use
inline constexpr std::uint32_t kPlayerView = 0x00451A40u;   // view matrix of camera 0
inline constexpr double kStepsPerSecond = 60.0;
inline constexpr double kMostSteps = 3.0;                   // for one picture, before the game slows down
inline constexpr int kHeadsetSpeed = 200;                   // percent of the console's processor, so that no refresh is missed

class HighRate {
public:
    // Top of the mission loop, before the pads are read.
    void loop_start(std::uint8_t *ram) {
        times_.mark(running_ ? (extra_ ? Times::kExtraRest : Times::kStepRest) : Times::kOther);
        ram_ = ram;
        release();
        picture_done();
        const bool paused = get<std::uint32_t>(kPauseFlag) != 0;
        // The world is more than a step behind the headset's clock: move it without showing the picture.
        const bool hurry = headset_ && running_ && !paused && time_ > 1.0 + 1e-6;
        const bool was_headset = headset_;
        if (!hurry) headset_ = next_picture();
        if (!hurry && !headset_ && xr::running()) {
            static unsigned times = 0;
            if (times++ % 300 == 0) std::fprintf(stderr, "[xr] the mission runs on the flat screen (picture %u)\n", number_);
        }
        const unsigned rate = headset_ ? std::max(xr::rate(), 61u) : wanted_rate();
        if (rate <= kStepsPerSecond) {
            stop();
            return;
        }
        // While the player has paused the game there is nothing to blend.
        const bool fresh = !running_ || paused || headset_ != was_headset;
        if (fresh) {
            running_ = !paused || g_lens.active();  // the headset's view needs its changes then too
            time_ = 1.0;
            extra_ = false;
            previous_.clear();
            have_previous_view_ = false;
            have_cockpit_ = false;
        }
        ps2::g_paced_by_headset = headset_;
        if (headset_ && !hurry) follow_headset(fresh);
        else if (!headset_) advance_ = kStepsPerSecond / rate, ps2::g_field_rate = rate;
        ps2::set_ee_speed(headset_ ? kHeadsetSpeed : 100);
        // time_: where this picture lies between the last two steps (0 to 1).
        // The step at the end of this run is due if the next picture lies past it.
        const double next = hurry ? time_ : time_ + advance_;
        extra_ = !paused && next <= 1.0 + 1e-6;
        next_time_ = extra_ ? next : next - 1.0;
        blend_ = running_ && time_ < 1.0 - 1e-6 ? static_cast<float>(std::max(time_, 0.0)) : 1.0f;
        if (extra_) {
            std::memcpy(pads_, ram + kPads, sizeof pads_);
            counter_ = get<std::uint32_t>(kStepCounter);
        }
        if (g_lens.active() || eye_shift_ != 0.0f) picture_open(hurry);
        log();
        tell(hurry);
    }

    // After the pads are read, before drawing.
    void draw_start() {
        if (!running_) return;
        if (extra_) {
            // The next step must see every button pressed since the last step.
            std::memcpy(ram_ + kPads, pads_, sizeof pads_);
            for (std::uint32_t p = 0; p < kPadCount; ++p) {
                put<std::uint16_t>(kPads + p * kPadSize + kPadPressed, 0);
                put<std::uint16_t>(kPads + p * kPadSize + kPadRepeat, 0);
            }
            // Some effects move in the drawing half of the loop.
            put<std::uint32_t>(kPauseFlag, 1);
        }
        drawing_ = true;
        in_cockpit_ = false;
        // The game's camera without the head; the newest pose goes on just before drawing.
        without_head_ = inverse(g_view_pose);
        view_ = get<Matrix>(kPlayerView) * without_head_;
        if (!have_previous_view_ || is_cut(previous_view_, view_)) blend_ = 1.0f;
        zoom_ = zoom_wanted(ram_);
        g_zoom = blend_ < 1.0f ? previous_zoom_ + (zoom_ - previous_zoom_) * blend_ : zoom_;
        fog_ = get<float>(kLensTable + kLensFog);
        put(kLensTable + kLensFog, fog_ / g_zoom);  // what comes closer stays as hazy as it was
        if (blend_ < 1.0f || g_head.active || g_zoom != 1.0f) change(kPlayerView, seen(zoomed(blend_ < 1.0f ? mix(previous_view_, view_) : view_)));
    }

    // An object is about to be drawn. `list` is the draw list, `offset` the
    // place of the object's 8-byte entry in it.
    void draw_object(std::uint32_t list, std::uint32_t offset) {
        if (!drawing_) return;
        const std::uint32_t entry_at = get<std::uint32_t>(list + 4u) + offset;
        const auto entry = get<std::uint64_t>(entry_at);
        const std::uint32_t object = get<std::uint32_t>(get<std::uint32_t>(list + 12u) + static_cast<std::uint32_t>(entry & 0x3FFFu) * 4u);
        const std::uint32_t at = get<std::uint32_t>(list + 8u) + static_cast<std::uint32_t>((entry >> 14) & 0x3FFFu) * 64u;
        const auto shared = changed_.find(at);  // two objects can use one matrix
        const Matrix stored = shared == changed_.end() ? get<Matrix>(at) : shared->second;
        // Cockpit parts are placed as seen from the pilot's seat, all else by the camera's view.
        const Matrix now = in_cockpit_ ? stored : stored * without_head_;
        const Place place{now, world_position(now, view_)};
        if (!extra_) current_[object].push_back(place);  // becomes previous_ at the step that follows
        if (shared != changed_.end()) {
            if (lit_.contains(at)) cut_off(entry_at, entry);
            return;
        }
        const Matrix *before = blend_ < 1.0f ? earlier(object, place) : nullptr;
        const Matrix place_now = before ? mix(*before, now) : now;
        if (in_cockpit_ && g_lens.active()) {
            // The game never cuts the cockpit off at the eye, as it could not turn. Ask for that.
            entries_.emplace_back(entry_at, entry);
            put(entry_at, entry | (0x1Full << 42));
        }
        if (in_cockpit_ && g_lens.active() && worn(now)) change(at, seen(far_out(compass(now) ? larger(place_now) : place_now)));
        else if (in_cockpit_ && g_lens.active()) change(at, seen(framing(place_now)));
        else if (g_lens.active() && own_gun(now)) {
            entries_.emplace_back(entry_at, entry);
            put(entry_at, entry | (0x1Full << 42));
            change(at, seen(aside(moved_back(place_now))));
        }
        else if (!in_cockpit_ && g_zoom != 1.0f) {
            // Cut off at the picture's edges, as it reaches further out now. Its light must not change.
            cut_off(entry_at, entry);
            change(at, seen(zoomed(place_now)));
            lit_.emplace(at, seen(place_now));
        }
        else if (before || g_head.active) change(at, seen(place_now));
    }

    // The object got its matrix twice, for its shape and for its light.
    void light_object(std::uint32_t object) {
        if (!drawing_ || lit_.empty()) return;
        const auto found = lit_.find(get<std::uint32_t>(object + 92u));
        if (found == lit_.end()) return;
        if (changed_.contains(kSpareMatrix)) put(kSpareMatrix, found->second);
        else change(kSpareMatrix, found->second);
        put(object + 92u, kSpareMatrix);
    }

    // A cloud of smoke or fire got its place in the view, at `at`. Those at the own gun
    // go aside with it while zoomed. Six times as large, they would fill the wide view
    // many times over, which takes the headset too long.
    void place_cloud(std::uint32_t at) {
        if (!drawing_ || g_zoom == 1.0f) return;
        constexpr float kOwn = 10.0f * kUnitsPerMetre, kFar = 30.0f * kUnitsPerMetre;
        Matrix m = get<Matrix>(at) * inverse(closer(kIdentity, g_zoom) * (g_head.active ? g_head.matrix : kIdentity));
        const float away = std::sqrt(m.m[12] * m.m[12] + m.m[13] * m.m[13] + m.m[14] * m.m[14]);
        if (away >= kFar) return;
        const float larger = 1.0f + (g_zoom - 1.0f) * std::fmax(0.0f, (away - kOwn) / (kFar - kOwn));
        m.m[12] *= g_zoom / larger, m.m[13] *= g_zoom / larger;  // the same direction at any size
        put(at, seen(closer(m, larger)));
    }

    // The world is drawn; the cockpit's instruments follow.
    void cockpit_start() {
        if (!drawing_) return;
        in_cockpit_ = true;
        if (headset_) xr::cockpit_drawn(number_);
    }

    // The world has been drawn; the game now moves it (or not).
    void draw_end() {
        times_.mark(!running_ ? Times::kOther : extra_ ? Times::kExtraDraw : Times::kStepDraw);
        if (!drawing_) return;
        drawing_ = false;
        put(kLensTable + kLensFog, fog_);
        for (const auto &[at, original] : changed_) put(at, original);
        changed_.clear();
        lit_.clear();
        for (const auto &[at, original] : entries_) put(at, original);
        entries_.clear();
        time_ = next_time_;
        if (!extra_) {
            previous_ = std::move(current_);
            previous_view_ = view_;
            previous_zoom_ = zoom_;
            have_previous_view_ = true;
            ++steps_;
        }
        current_.clear();
    }

    // The cockpit is drawn after the step, from its own pitch, heading and roll
    // (radians). They are blended the same way, so the compass turns evenly.
    void cockpit(std::uint8_t *ram, std::uint32_t at) {
        if (!running_) return;
        ram_ = ram;
        Vector now = get<Vector>(at);
        if (extra_) {
            now = cockpit_;  // the game did not write it again
        } else {
            previous_cockpit_ = have_cockpit_ ? cockpit_ : now;
            cockpit_ = now;
            have_cockpit_ = true;
        }
        const auto turn = [&](float from, float to) {
            const float d = std::remainder(to - from, 6.28318531f);
            return std::fabs(d) > 0.5f ? to : to - d * (1.0f - static_cast<float>(std::clamp(time_, 0.0, 1.0)));
        };
        put(at, Vector{turn(previous_cockpit_.x, now.x), turn(previous_cockpit_.y, now.y), turn(previous_cockpit_.z, now.z)});
    }

    // The game looks at its pause flag to draw the pause menu.
    void hide_pause() { if (extra_ && running_) put<std::uint32_t>(kPauseFlag, 0); }
    void show_pause() { if (extra_ && running_) put<std::uint32_t>(kPauseFlag, 1); }

    // This picture is drawn between two steps: the world and its sounds stay as they are.
    bool extra() const { return extra_ && running_; }

    // End of the loop's work, on every path.
    void release() {
        if (!extra_ || !running_) return;
        put<std::uint32_t>(kPauseFlag, 0);
        put<std::uint32_t>(kStepCounter, counter_);
        extra_ = false;
    }

    // The mission is over: menus and loading run at the original rate.
    void loop_end() {
        release();
        picture_done();
        running_ = false;
        stop();
    }

private:
    // GGB_TIME=1: processor time of the mission loop's two halves, every 300 pictures.
    struct Times {
        enum Part { kStepDraw, kStepRest, kExtraDraw, kExtraRest, kOther };
        double last = 0, sum[5] = {};
        unsigned count[5] = {};
        void mark(Part part) {
            static const bool on = std::getenv("GGB_TIME") != nullptr;
            if (!on) return;
            timespec t{};
            clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
            const double now = static_cast<double>(t.tv_sec) * 1e3 + static_cast<double>(t.tv_nsec) / 1e6;
            if (last > 0) sum[part] += now - last, ++count[part];
            last = now;
            if (count[kStepRest] + count[kExtraRest] < 300) return;
            const auto mean = [&](Part p) { return count[p] ? sum[p] / count[p] : 0.0; };
            std::fprintf(stderr, "[ggb-time] step pictures: draw %.2f ms, move and cockpit %.2f ms; extra pictures: draw %.2f ms, cockpit %.2f ms\n",
                         mean(kStepDraw), mean(kStepRest), mean(kExtraDraw), mean(kExtraRest));
            *this = Times{now};
        }
    };
    struct Vector { float x, y, z; };
    struct Place { Matrix matrix; Vector world; };
    static constexpr float kLongestStep = 150.0f;  // game units in 1/60 s; further is another object

    // GGB_RATE: pictures per second. 60 or less is the original game.
    static unsigned wanted_rate() {
        static const unsigned rate = [] {
            const char *spec = std::getenv("GGB_RATE");
            return spec ? static_cast<unsigned>(std::clamp(std::atoi(spec), 0, 240)) : 72u;
        }();
        return rate;
    }

    template <typename T> T get(std::uint32_t at) const {
        T v;
        std::memcpy(&v, ram_ + (at & (ps2::kRamSize - 1u)), sizeof v);
        return v;
    }
    template <typename T> void put(std::uint32_t at, const T &v) { std::memcpy(ram_ + (at & (ps2::kRamSize - 1u)), &v, sizeof v); }

    void change(std::uint32_t at, const Matrix &m) {
        changed_.emplace(at, get<Matrix>(at));
        put(at, m);
    }

    // Where the object was one step ago; null: not known, or it jumped.
    const Matrix *earlier(std::uint32_t object, const Place &place) const {
        const auto found = previous_.find(object);
        if (found == previous_.end()) return nullptr;
        const Matrix &now = place.matrix;
        // The same model can be drawn many times: take the nearest one, either
        // in the world (scenery, enemies) or as seen by the camera (own mech).
        const Place *best = nullptr;
        float nearest = kLongestStep * kLongestStep;
        for (const Place &p : found->second) {
            const float d = std::min(distance2(p.world, place.world), distance2({p.matrix.m[12], p.matrix.m[13], p.matrix.m[14]}, {now.m[12], now.m[13], now.m[14]}));
            if (d < nearest) nearest = d, best = &p;
        }
        return best && same_facing(best->matrix, now) ? &best->matrix : nullptr;
    }

    // From the pilot's seat to the head. The renderer does the rest, for each eye.
    // Asks the game to cut the object off at the picture's edges and at the eye.
    void cut_off(std::uint32_t entry_at, std::uint64_t entry) {
        entries_.emplace_back(entry_at, entry);
        put(entry_at, entry | (0x1Full << 42));
    }
    static Matrix zoomed(const Matrix &m) {
        return closer(m, g_zoom);
    }
    // The gun leaves the view when zooming in, as in the original, but keeps its shape.
    static Matrix aside(Matrix m) {
        m.m[12] *= g_zoom, m.m[13] *= g_zoom;
        return m;
    }
    static Matrix seen(const Matrix &m) { return g_head.active ? m * g_head.matrix : m; }

    // The compass and the two ladders beside the view belong to the flat texts and
    // the crosshair, which have no distance. Far away and as much larger they look
    // the same, and both eyes see them in one place with those.
    static bool worn(const Matrix &m) { return m.m[13] > -1.0f; }
    static bool compass(const Matrix &m) { return m.m[13] > 1.0f; }
    static Matrix far_out(Matrix m) {
        constexpr float by = 40.0f;
        for (int i = 0; i < 16; ++i) if (i % 4 != 3) m.m[i] *= by;
        return m;
    }

    // The compass goes with the flat texts. The ladders need nothing: the original
    // draws them with a lens of 105 degrees.
    static Matrix larger(Matrix m) {
        const float by = hud_scale();
        for (int i = 0; i < 16; i += 4) m.m[i] *= by, m.m[i + 1] *= by;
        return m;
    }

    // The original's instruments fill the bottom of its picture, cut off by the edge.
    // Larger and further out, they do the same in the headset's view.
    static Matrix framing(Matrix m) {
        const float by = frame_scale();
        for (int i = 0; i < 12; ++i) if (i % 4 != 3) m.m[i] *= by;
        m.m[12] *= by;
        m.m[13] = m.m[13] * by - std::fmax(0.0f, g_lens.down - by * kPictureHeight / 2.0f / kGameFocalY) * m.m[14];
        return m;
    }

    // The gun is fixed to the camera, a few metres away, and points straight ahead.
    static bool own_gun(const Matrix &m) {
        if (std::fabs(m.m[12]) > 45.0f || std::fabs(m.m[13]) > 45.0f || m.m[14] < 0.0f || m.m[14] > 60.0f) return false;
        const float length = std::sqrt(m.m[0] * m.m[0] + m.m[1] * m.m[1] + m.m[2] * m.m[2]);
        return std::fmax(std::fabs(m.m[2]), std::fmax(std::fabs(m.m[6]), std::fabs(m.m[10]))) > 0.995f * length;
    }
    // Back beside the pilot, until the muzzle appears as far out as it should.
    static Matrix moved_back(Matrix m) {
        constexpr float kMuzzle = 54.0f;  // units ahead of the camera
        m.m[14] -= kMuzzle * (1.0f - 1.0f / frame_scale());
        return m;
    }

    // Asks the headset about the next picture. False: there is no headset.
    // GGB_STEREO: half the distance between the eyes in game units, for tests without one.
    bool next_picture() {
        static const float shift = [] {
            const char *spec = std::getenv("GGB_STEREO");
            return spec ? static_cast<float>(std::atof(spec)) : 0.0f;
        }();
        ++number_;
        xr::View view;
        if (xr::next_pair(number_, view)) {
            g_head = pose_from_headset(view.orientation, view.position);
            g_lens = {view.tan_x, view.tan_x, view.tan_y, view.tan_y};
            eye_shift_ = view.half_eye_distance * kUnitsPerMetre;
            shown_at_ = view.seconds;
            return true;
        }
        eye_shift_ = shift;
        // GGB_CLOCK: behaves like a headset that shows so many pictures a second.
        static const double test_rate = [] {
            const char *spec = std::getenv("GGB_CLOCK");
            return spec ? std::atof(spec) : 0.0;
        }();
        if (test_rate <= 0.0) return false;
        // every picture lasts whole refreshes of 72 a second
        shown_at_ = std::ceil(number_ * 72.0 / test_rate) / 72.0;
        return true;
    }

    // The headset's clock decides what moment of the world a picture shows, so the
    // game keeps its speed when pictures are late. The console's own clock, which
    // the sound runs by, is led along.
    void follow_headset(bool fresh) {
        const double console = static_cast<double>(ps2::now()) / ps2::kEeClock;
        // Headsets tell uneven times, now and then even an earlier one than before. The
        // world follows a clock that goes evenly and is drawn towards what they tell.
        const double steps = (shown_at_ - last_shown_at_) * kStepsPerSecond;
        last_shown_at_ = shown_at_;
        if (fresh || std::fabs(steps) > kStepsPerSecond || std::fabs(shown_at_ - clock_) > 0.5) {
            clock_ = shown_at_;
            origin_ = clock_ * kStepsPerSecond - static_cast<double>(steps_);
            advance_ = kStepsPerSecond / std::max(xr::rate(), 61u);
        } else {
            advance_ += 0.1 * (std::clamp(steps, 0.0, 2.0 * kMostSteps) - advance_);
            const double even = advance_ / kStepsPerSecond, off = shown_at_ - (clock_ + even);
            clock_ += even + std::clamp(0.1 * off, -0.5 * even, 0.5 * even);
        }
        time_ = clock_ * kStepsPerSecond - origin_ - static_cast<double>(steps_) + 1.0;  // below 0: the world waits
        if (time_ > kMostSteps) {  // too slow for the original speed
            origin_ += time_ - kMostSteps;
            time_ = kMostSteps;
        }
        double behind = (shown_at_ - sound_origin_) - console;
        if (std::fabs(behind) > 0.25) sound_origin_ += behind, behind = 0.0;
        const double refresh = std::clamp(advance_ / kStepsPerSecond / std::max(1.0, advance_) + 0.1 * behind, 1.0 / 180.0, 1.0 / 30.0);
        ps2::g_field_rate = static_cast<std::uint32_t>(std::lround(1.0 / refresh));
    }

    // What the game draws from here on is one picture, for both eyes.
    void picture_open(bool nobody_sees) {
        ps2::PictureView v{};
        v.number = number_;
        v.discard = nobody_sees;
        const Lens lens = g_lens.active() ? g_lens : Lens{320.0f / kGameFocalX, 320.0f / kGameFocalX, 224.0f / kGameFocalY, 224.0f / kGameFocalY};
        v.lens_x = kPictureWidth / (lens.left + lens.right);
        v.lens_y = kPictureHeight / (lens.up + lens.down);
        v.flat_x = flat_focal_x();
        v.flat_y = flat_focal_y();
        v.eye_shift = eye_shift_ * v.lens_x;
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) v.turn[i][j] = g_head.matrix.m[i * 4 + j];
        ps2::g_eye_pictures = true;
        ps2::picture_begins(v);
        picture_open_ = true;
    }
    void picture_done() {
        if (picture_open_) ps2::picture_ends();
        picture_open_ = false;
    }

    void stop() {
        g_zoom = 1.0f;
        ps2::g_eye_pictures = false;
        ps2::g_field_rate = 0;
        ps2::g_paced_by_headset = false;
        ps2::set_ee_speed(100);
    }

    // Element by element. A step turns things by a few degrees at most, and
    // doing the same for camera and objects keeps them in step with each other.
    Matrix mix(const Matrix &a, const Matrix &b) const {
        Matrix r;
        for (int i = 0; i < 16; ++i) r.m[i] = a.m[i] + (b.m[i] - a.m[i]) * blend_;
        return r;
    }

    // Row vectors: camera = world * R + t, and R is a rotation.
    static Vector world_position(const Matrix &object, const Matrix &view) {
        const float x = object.m[12] - view.m[12], y = object.m[13] - view.m[13], z = object.m[14] - view.m[14];
        return {x * view.m[0] + y * view.m[1] + z * view.m[2], x * view.m[4] + y * view.m[5] + z * view.m[6], x * view.m[8] + y * view.m[9] + z * view.m[10]};
    }
    static float distance2(Vector a, Vector b) {
        const float x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
        return x * x + y * y + z * z;
    }
    // Less than about 30 degrees apart (matrices may be scaled).
    static bool same_facing(const Matrix &a, const Matrix &b) {
        for (int row = 0; row < 12; row += 4) {
            const float dot = a.m[row] * b.m[row] + a.m[row + 1] * b.m[row + 1] + a.m[row + 2] * b.m[row + 2];
            const float aa = a.m[row] * a.m[row] + a.m[row + 1] * a.m[row + 1] + a.m[row + 2] * a.m[row + 2];
            const float bb = b.m[row] * b.m[row] + b.m[row + 1] * b.m[row + 1] + b.m[row + 2] * b.m[row + 2];
            if (dot < 0.0f || dot * dot < 0.75f * aa * bb) return false;
        }
        return true;
    }
    static bool is_cut(const Matrix &a, const Matrix &b) {
        const Matrix origin{{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}};
        return !same_facing(a, b) || distance2(world_position(origin, a), world_position(origin, b)) > kLongestStep * kLongestStep;
    }

    void log() {
        static const bool on = std::getenv("GGB_RATE_LOG") != nullptr;
        if (on) std::fprintf(stderr, "[rate] steps %llu time %.4f extra %d shown %.4f console %.4f field %u\n", steps_, time_, extra_ ? 1 : 0, shown_at_,
                             static_cast<double>(ps2::now()) / ps2::kEeClock, ps2::g_field_rate.load());
        if (!on) return;
        const Matrix v = get<Matrix>(kPlayerView);  // where the mech is, and where it looks
        const Vector at = world_position(Matrix{{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}}, v);
        std::fprintf(stderr, "[mech] at %.1f %.1f %.1f facing %.4f %.4f %.4f\n", at.x, at.y, at.z, v.m[2], v.m[6], v.m[10]);
    }

    // What the mission does, every ten seconds or so in the headset's log.
    void tell(bool hurry) {
        static const bool on = std::getenv("GGB_XR_LOG") != nullptr;
        if (!on || !headset_) return;
        const Matrix v = get<Matrix>(kPlayerView);
        const Vector at = world_position(Matrix{{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}}, v);
        if (!told_.passes) told_ = {.at = at, .since = shown_at_, .console = static_cast<double>(ps2::now()) / ps2::kEeClock, .steps = steps_, .look_x = v.m[2], .look_z = v.m[10]};
        ++told_.passes;
        told_.hurries += hurry;
        const float moved = std::sqrt(distance2(at, told_.at)), turned = std::fabs(std::atan2(told_.look_x * v.m[10] - told_.look_z * v.m[2], told_.look_x * v.m[2] + told_.look_z * v.m[10]));
        if (moved < 1000.0f) told_.way += moved;  // else it was put somewhere else
        told_.turn += turned;
        told_.at = at, told_.look_x = v.m[2], told_.look_z = v.m[10];
        const double seconds = shown_at_ - told_.since;
        if (seconds < 10.0) return;
        std::fprintf(stderr, "[mission] in %.1f s: %u passes (%u unseen), %llu steps, console %.1f s, the mech went %.0f m and turned %.0f degrees; %s\n", seconds, told_.passes, told_.hurries,
                     steps_ - told_.steps, static_cast<double>(ps2::now()) / ps2::kEeClock - told_.console, static_cast<double>(told_.way) / kUnitsPerMetre, static_cast<double>(told_.turn) * 57.29578,
                     xr::input_told().c_str());
        told_ = {};
    }
    struct Told {
        Vector at{};
        double since = 0, console = 0;
        unsigned long long steps = 0;
        float look_x = 0, look_z = 0, way = 0, turn = 0;
        unsigned passes = 0, hurries = 0;
    } told_;

    Times times_;
    std::uint8_t *ram_ = nullptr;
    bool headset_ = false, in_cockpit_ = false;
    float eye_shift_ = 0.0f;
    std::uint32_t number_ = 0;  // of the picture
    bool picture_open_ = false;
    double shown_at_ = 0.0, last_shown_at_ = 0.0;  // seconds on the headset's clock
    double clock_ = 0.0, origin_ = 0.0, sound_origin_ = 0.0, advance_ = 1.0;  // steps from one picture to the next
    Matrix without_head_ = kIdentity;
    bool running_ = false, extra_ = false, drawing_ = false, have_previous_view_ = false;
    double time_ = 1.0, next_time_ = 1.0;
    float blend_ = 1.0f;
    unsigned long long steps_ = 0;
    std::uint32_t counter_ = 0;
    std::uint8_t pads_[kPadSize * kPadCount] = {};
    Matrix view_{}, previous_view_{};
    Vector cockpit_{}, previous_cockpit_{};
    bool have_cockpit_ = false;
    float zoom_ = 1.0f, previous_zoom_ = 1.0f, fog_ = 0.0f;
    std::unordered_map<std::uint32_t, std::vector<Place>> previous_, current_;
    std::vector<std::pair<std::uint32_t, std::uint64_t>> entries_;  // draw list entries, the same way
    std::unordered_map<std::uint32_t, Matrix> lit_;      // while zoomed in: the matrix for the light of what has its own there
    std::unordered_map<std::uint32_t, Matrix> changed_;  // where, and what the game had there
};

inline HighRate g_high_rate;

}  // namespace ggb
