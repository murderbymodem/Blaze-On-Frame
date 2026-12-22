// Cuts the pictures for the Steam library out of a scan of the game's original
// cover, on the player's own headset.
// usage: pictures <cover scan .jpg> <logo .png> <output folder>
//
// The scan is the whole sleeve (back, spine, front), 6450 x 4294:
// https://archive.org/details/GungriffonBlazeManual
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_RESIZE_IMPLEMENTATION
#include "stb_image.h"
#include "stb_image_resize.h"
#include "stb_image_write.h"

struct Picture {
    int w = 0, h = 0;
    std::vector<std::uint8_t> p;  // red, green, blue, cover

    Picture() = default;
    Picture(int width, int height) : w(width), h(height), p(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4, 255) {}
    std::uint8_t *at(int x, int y) { return &p[(static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 4]; }
    const std::uint8_t *at(int x, int y) const { return const_cast<Picture *>(this)->at(x, y); }

    bool load(const char *path) {
        int n = 0;
        std::uint8_t *data = stbi_load(path, &w, &h, &n, 4);
        if (!data) return std::fprintf(stderr, "%s: %s\n", path, stbi_failure_reason()), false;
        p.assign(data, data + static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
        stbi_image_free(data);
        return true;
    }
    Picture cut(int x, int y, int width, int height, int to_w, int to_h) const {
        Picture out(to_w, to_h);
        stbir_resize_uint8_srgb(at(x, y), width, height, w * 4, out.p.data(), to_w, to_h, 0, 4, 3, 0);
        return out;
    }
    Picture sized(int to_w, int to_h) const { return cut(0, 0, w, h, to_w, to_h); }
    // `strength(x)`: how much of the other picture's column x counts
    void lay(const Picture &other, int left, int top, auto &&strength) {
        for (int y = std::max(0, -top); y < std::min(other.h, h - top); ++y)
            for (int x = std::max(0, -left); x < std::min(other.w, w - left); ++x) {
                const std::uint8_t *from = other.at(x, y);
                std::uint8_t *to = at(left + x, top + y);
                const float a = static_cast<float>(from[3]) / 255.0f * strength(x);
                for (int i = 0; i < 3; ++i) to[i] = static_cast<std::uint8_t>(std::lround(static_cast<float>(to[i]) + (static_cast<float>(from[i]) - static_cast<float>(to[i])) * a));
            }
    }
    void darken(auto &&factor) {
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                for (int i = 0; i < 3; ++i) at(x, y)[i] = static_cast<std::uint8_t>(static_cast<float>(at(x, y)[i]) * factor(x));
    }
    bool jpg(const std::string &path) const {
        std::vector<std::uint8_t> rgb;
        for (std::size_t i = 0; i < p.size(); i += 4) rgb.insert(rgb.end(), {p[i], p[i + 1], p[i + 2]});
        return stbi_write_jpg(path.c_str(), w, h, 3, rgb.data(), 92) != 0;
    }
    bool png(const std::string &path) const { return stbi_write_png(path.c_str(), w, h, 4, p.data(), w * 4) != 0; }
};

// The machine on the right at full height, its sky going on to the left.
Picture banner(const Picture &art, int w, int h) {
    const int own = art.w * h / art.h;
    const Picture sharp = art.sized(own, h);
    // the sky: the colours of the painting's right edge, where nothing else is
    const Picture sky = art.cut(art.w - 460, 0, 460, art.h, 3, 5).sized(w, h);
    Picture out(w, h);
    const auto full = [](int) { return 1.0f; };
    out.lay(sky, 0, 0, full);
    out.darken([&](int x) { return 0.55f + 0.45f * std::min(1.0f, static_cast<float>(x) / (static_cast<float>(w) * 0.6f)); });
    const float soft = static_cast<float>(own) * 0.22f;
    out.lay(sharp, w - own, 0, [&](int x) {
        const float t = std::min(1.0f, static_cast<float>(x) / soft);
        return t * t * (3 - 2 * t);
    });
    return out;
}

int main(int argc, char **argv) {
    if (argc != 4) return std::fprintf(stderr, "usage: %s <cover scan> <logo> <output folder>\n", argv[0]), 2;
    Picture scan, logo;
    if (!scan.load(argv[1]) || !logo.load(argv[2])) return 1;
    if (scan.w != 6450 || scan.h != 4294) return std::fprintf(stderr, "not the expected scan\n"), 1;
    const std::string out = std::string(argv[3]) + "/";
    const auto full = [](int) { return 1.0f; };

    // The front. Steam's covers are a little taller: the black band on top grows.
    const int width = 1200, height = 1800, left = 3406, front = 6440 - left, tall = 4285 * width / front;
    Picture cover(width, height);
    const Picture face = scan.cut(left, 4, front, 4285, width, tall);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) std::copy_n(face.at(std::min(x, 20), 6), 4, cover.at(x, y));
    cover.lay(face, 0, height - tall, full);

    // the painting without the letters around it
    const Picture art = scan.cut(3545, 720, 2760, 2330, 2760, 2330);
    const Picture hero = banner(art, 3840, 1240);
    Picture wide = banner(art, 920, 430);
    const int across = 440;
    wide.lay(logo.sized(across, logo.h * across / logo.w), 26, (430 - logo.h * across / logo.w) / 2, full);
    const Picture icon = scan.cut(4080, 1480, 1500, 1500, 256, 256);

    const bool good = cover.jpg(out + "cover.jpg") && hero.jpg(out + "hero.jpg") && wide.jpg(out + "wide.jpg") && logo.png(out + "logo.png") && icon.png(out + "icon.png");
    if (!good) std::fprintf(stderr, "cannot write to %s\n", argv[3]);
    return good ? 0 : 1;
}
