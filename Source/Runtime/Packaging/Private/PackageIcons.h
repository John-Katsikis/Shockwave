// Icons for packages: the game's PNG resized and wrapped the way each desktop wants it
// (docs/Packaging.md#icons).
#pragma once

#include <Assets/Image.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace shockwave::packaging {

// `image` scaled to size x size: an area average when shrinking (crisp, no aliasing),
// bilinear when growing. The image must be square.
Image resizeIcon(const Image& image, uint32_t size);
// A macOS .icns: PNG entries from 16 up to the image's own size (at most 1024). The entry of
// the image's own size is `sourcePng` as it is, when given (smaller: it's compressed).
std::vector<uint8_t> makeIcns(const Image& image, const std::vector<uint8_t>& sourcePng = {});
// A Windows .ico: PNG entries of 16, 24, 32, 48, 64, 128 and 256 pixels.
std::vector<uint8_t> makeIco(const Image& image);
// The sizes makeIco writes, in its order (the program's icon resources use the same).
const std::vector<uint32_t>& icoSizes();
// Windows only: writes the icon into the program's resources (what Explorer, the taskbar and
// SDL's window show). False, with why.
bool embedWindowsIcon(const std::filesystem::path& program, const Image& image, std::string& error);

}   // namespace shockwave::packaging
