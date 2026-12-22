// Prepares the game's VU0 programs (small vector programs that the main
// processor calls about 4,000 times per picture) for the recompiler's vurecomp,
// so that they are compiled and not interpreted.
// usage: vu0_programs <SLUS_200.80> <output folder>
//
// They are one block of code in the main program (USA release), stored in two
// pieces. Only its place and its entry points are written here; the code itself
// comes from the player's own disc.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "ps2/vu_ops.hpp"

int main(int argc, char **argv) {
    if (argc != 3) return std::fprintf(stderr, "usage: %s <SLUS_200.80> <output folder>\n", argv[0]), 2;
    std::ifstream in(argv[1], std::ios::binary);
    const std::vector<char> file((std::istreambuf_iterator<char>(in)), {});
    constexpr std::size_t kFirst = 0x848A8, kSecond = 0x850B0, kPiece = 0x800, kSecondSize = 0x700;
    if (file.size() < kSecond + kSecondSize) return std::fprintf(stderr, "%s: not the expected program\n", argv[1]), 1;
    std::vector<std::uint8_t> code(4096);
    std::memcpy(code.data(), file.data() + kFirst, kPiece);
    std::memcpy(code.data() + kPiece, file.data() + kSecond, kSecondSize);
    // a separate small program, started at 0 (the rest of its memory does not matter)
    constexpr std::size_t kOther = 0x892D8, kOtherSize = 0x1D0;
    if (file.size() < kOther + kOtherSize) return std::fprintf(stderr, "%s: not the expected program\n", argv[1]), 1;
    std::vector<std::uint8_t> other(4096);
    std::memcpy(other.data(), file.data() + kOther, kOtherSize);

    const auto write = [&](const std::vector<std::uint8_t> &image, std::uint32_t entry) {
        const auto key = ps2::vu::program_key(image.data(), ps2::vu::reachable(image.data(), 4095u, entry), entry);
        char name[32];
        std::snprintf(name, sizeof name, "/%016llX_%04X.bin", static_cast<unsigned long long>(key), entry);
        std::ofstream out(argv[2] + std::string(name), std::ios::binary);
        return static_cast<bool>(out.write(reinterpret_cast<const char *>(image.data()), 4096));
    };
    // every address that a VCALLMS instruction in the game names
    constexpr std::uint32_t entries[] = {0x000, 0x080, 0x100, 0x140, 0x1C0, 0x240, 0x2A0, 0x340, 0x3C8, 0x508, 0x648, 0x6C8,
                                         0x748, 0x890, 0x9D8, 0xA40, 0xAA8, 0xB08, 0xB68, 0xC18, 0xCC8, 0xD68, 0xE08, 0xE80};
    bool good = write(other, 0);
    for (const std::uint32_t entry : entries) good = write(code, entry) && good;
    if (!good) return std::fprintf(stderr, "cannot write to %s\n", argv[2]), 1;
    std::printf("%zu VU0 programs prepared\n", std::size(entries) + 1);
}
