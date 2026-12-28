// A game's icon: one PNG in the project (Package.swpackage's icon), made into what each
// platform shows: a .ico in the Windows program, a .icns in the macOS app, a PNG for Linux
// desktop menus and a BMP the game's own window shows (docs/Packaging.md).
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace shockwave::packaging {

// A square RGBA picture, 8 bits a channel, not premultiplied.
struct IconImage {
    int size = 0;
    std::vector<uint8_t> rgba;
};

// The smallest and suggested sizes of an icon's PNG, in pixels.
constexpr int kIconMinimumSize = 16;
constexpr int kIconSuggestedSize = 512;

// Reads a PNG, padding a picture that isn't square with transparency, centred. False, with
// why, when it isn't a PNG or is smaller than kIconMinimumSize.
bool loadIcon(const std::filesystem::path& png, IconImage& out, std::string& error);
// The icon at another size: averaged down, or smoothly scaled up.
IconImage resizeIcon(const IconImage& icon, int size);

std::vector<uint8_t> iconPng(const IconImage& icon, int size);
// A 32-bit BMP with alpha, which SDL_LoadBMP reads (the window icon).
std::vector<uint8_t> iconBmp(const IconImage& icon, int size);
// A Windows .ico: 16 to 48 pixels as bitmaps, 256 as PNG.
std::vector<uint8_t> iconIco(const IconImage& icon);
// A macOS .icns: PNG entries from 16 to 1024 pixels.
std::vector<uint8_t> iconIcns(const IconImage& icon);

// Puts the icon into a Windows program's resources, so Explorer and the taskbar show it.
// Only on Windows; false elsewhere, with why.
bool embedWindowsIcon(const std::filesystem::path& program, const IconImage& icon, std::string& error);

}   // namespace shockwave::packaging
