// Tests src/controller_panel.hpp: what is drawn again piece by piece must be the same
// picture as one drawn at once. With a folder as argument it also writes pictures.
//   clang++ -std=c++20 -O2 -o /tmp/panel tests/test_controller_panel.cpp && /tmp/panel [folder]
#include "../src/controller_panel.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>

using ggb::ControllerPanel;
using ggb::Controllers;

int main(int count, char **words) {
    std::mt19937 dice(1);
    const auto chance = [&](float p) { return std::uniform_real_distribution<float>(0, 1)(dice) < p; };
    const auto some = [&] { return std::uniform_real_distribution<float>(-1, 1)(dice); };
    ControllerPanel kept;
    Controllers now;
    kept.update(now);
    double took = 0, most = 0;
    int changes = 0;
    for (int i = 0; i < 400; ++i) {
        for (int b = 0; b < Controllers::kButtons; ++b)
            if (chance(0.15f)) now.pressed[static_cast<std::size_t>(b)] = !now.pressed[static_cast<std::size_t>(b)];
        for (int h = 0; h < 2; ++h) {
            const auto hand = static_cast<std::size_t>(h);
            if (chance(0.4f)) now.trigger[hand] = std::max(0.0f, some());
            if (chance(0.6f)) now.stick[hand] = {some(), some()};
        }
        const auto start = std::chrono::steady_clock::now();
        changes += kept.update(now);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        took += ms, most = std::max(most, ms);
        if (kept.update(now)) return std::printf("FAIL  a picture without a change was drawn again\n"), 1;
        if (i % 8) continue;
        ControllerPanel fresh;
        fresh.update(now);
        if (fresh.pixels() != kept.pixels()) return std::printf("FAIL  picture %d has remains of the one before\n", i), 1;
    }
    // Nothing may be left around the two: the edges, where the picture is cut, and the gap in the middle.
    for (int y = 0; y < ControllerPanel::kHeight; ++y)
        for (int x = 0; x < ControllerPanel::kWidth; ++x) {
            const bool edge = y < 2 || y > ControllerPanel::kHeight - 3 || x < 2 || x > ControllerPanel::kWidth - 3 || std::abs(x - ControllerPanel::kWidth / 2) < 3;
            const std::uint8_t *p = &kept.pixels()[static_cast<std::size_t>(y * ControllerPanel::kWidth + x) * 4];
            if (edge && (p[0] || p[1] || p[2] || p[3])) return std::printf("FAIL  light at the edge, %d %d\n", x, y), 1;
        }
    std::printf("ok    %d changes, %.2f ms each, %.2f ms at most\n", changes, took / 400, most);
    took = 0;
    for (int i = 0; i < 100; ++i) {
        now.stick[0] = {some(), some()};
        const auto start = std::chrono::steady_clock::now();
        kept.update(now);
        took += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    }
    std::printf("ok    %.2f ms for a moved stick\n", took / 100);
    if (count > 1) {
        const auto write = [&](const char *name, const Controllers &c) {
            ControllerPanel p;
            p.update(c);
            std::FILE *f = std::fopen((std::string(words[1]) + "/" + name + ".pam").c_str(), "wb");
            if (!f) return;
            std::fprintf(f, "P7\nWIDTH %d\nHEIGHT %d\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n", ControllerPanel::kWidth, ControllerPanel::kHeight);
            std::fwrite(p.pixels().data(), 1, p.pixels().size(), f);
            std::fclose(f);
        };
        write("rest", {});
        Controllers busy;
        busy.pressed[Controllers::kUp] = busy.pressed[Controllers::kA] = busy.pressed[Controllers::kLeftBumper] = busy.pressed[Controllers::kMenu] = true;
        busy.trigger = {0.4f, 1};
        busy.stick = {{{-0.7f, 0.7f}, {0, 1}}};
        write("busy", busy);
    }
}
