#include "PackageIcons.h"

#include <algorithm>
#include <cmath>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace shockwave::packaging {

namespace {

void putBig32(std::vector<uint8_t>& out, uint32_t value) {
    for (int shift = 24; shift >= 0; shift -= 8) out.push_back(uint8_t(value >> shift));
}

void putLittle16(std::vector<uint8_t>& out, uint32_t value) {
    out.push_back(uint8_t(value));
    out.push_back(uint8_t(value >> 8));
}

void putLittle32(std::vector<uint8_t>& out, uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8) out.push_back(uint8_t(value >> shift));
}

std::vector<uint8_t> png(const Image& image, uint32_t size) {
    const Image scaled = resizeIcon(image, size);
    return encodePngRgba8(scaled.width, scaled.height, scaled.rgba);
}

}   // namespace

Image resizeIcon(const Image& image, uint32_t size) {
    Image out;
    out.width = out.height = size;
    out.rgba.assign(size_t(size) * size * 4, 0);
    const uint32_t from = image.width;
    if (from == 0 || image.height != from || image.rgba.size() < size_t(from) * from * 4 || size == 0) return out;
    if (from == size) {
        out.rgba.assign(image.rgba.begin(), image.rgba.begin() + ptrdiff_t(size_t(from) * from * 4));
        return out;
    }
    const double scale = double(from) / size;
    for (uint32_t y = 0; y < size; ++y) {
        for (uint32_t x = 0; x < size; ++x) {
            // Colour weighted by alpha, so transparent pixels don't darken the edges.
            double sum[4] = {0, 0, 0, 0}, weight = 0;
            auto sample = [&](uint32_t sx, uint32_t sy, double w) {
                const uint8_t* p = &image.rgba[(size_t(sy) * from + sx) * 4];
                const double a = p[3] / 255.0;
                for (int c = 0; c < 3; ++c) sum[c] += p[c] * a * w;
                sum[3] += a * w;
                weight += w;
            };
            if (scale > 1.0) {   // shrinking: every source pixel the output pixel covers
                const double x0 = x * scale, x1 = (x + 1) * scale, y0 = y * scale, y1 = (y + 1) * scale;
                for (uint32_t sy = uint32_t(y0); sy < std::min<uint32_t>(from, uint32_t(std::ceil(y1))); ++sy) {
                    const double wy = std::min<double>(sy + 1, y1) - std::max<double>(sy, y0);
                    for (uint32_t sx = uint32_t(x0); sx < std::min<uint32_t>(from, uint32_t(std::ceil(x1))); ++sx) {
                        const double wx = std::min<double>(sx + 1, x1) - std::max<double>(sx, x0);
                        if (wx > 0 && wy > 0) sample(sx, sy, wx * wy);
                    }
                }
            } else {   // growing: bilinear between the four nearest
                const double fx = std::clamp((x + 0.5) * scale - 0.5, 0.0, double(from - 1));
                const double fy = std::clamp((y + 0.5) * scale - 0.5, 0.0, double(from - 1));
                const uint32_t ix = uint32_t(fx), iy = uint32_t(fy);
                const uint32_t jx = std::min(ix + 1, from - 1), jy = std::min(iy + 1, from - 1);
                const double tx = fx - ix, ty = fy - iy;
                sample(ix, iy, (1 - tx) * (1 - ty));
                sample(jx, iy, tx * (1 - ty));
                sample(ix, jy, (1 - tx) * ty);
                sample(jx, jy, tx * ty);
            }
            uint8_t* o = &out.rgba[(size_t(y) * size + x) * 4];
            if (weight <= 0) continue;
            const double alpha = sum[3] / weight;
            for (int c = 0; c < 3; ++c)
                o[c] = uint8_t(std::clamp(sum[3] > 0 ? sum[c] / sum[3] + 0.5 : 0.0, 0.0, 255.0));
            o[3] = uint8_t(std::clamp(alpha * 255.0 + 0.5, 0.0, 255.0));
        }
    }
    return out;
}

std::vector<uint8_t> makeIcns(const Image& image, const std::vector<uint8_t>& sourcePng) {
    // PNG-backed types: icp4 16, icp5 32, icp6 64, ic07 128, ic08 256, ic09 512, ic10 1024.
    static const struct {
        const char* type;
        uint32_t size;
    } kTypes[] = {{"icp4", 16},  {"icp5", 32},  {"icp6", 64},   {"ic07", 128},
                  {"ic08", 256}, {"ic09", 512}, {"ic10", 1024}};
    std::vector<uint8_t> body;
    for (const auto& entry : kTypes) {
        if (entry.size > image.width) break;
        const std::vector<uint8_t> data =
            entry.size == image.width && !sourcePng.empty() ? sourcePng : png(image, entry.size);
        body.insert(body.end(), entry.type, entry.type + 4);
        putBig32(body, uint32_t(data.size() + 8));
        body.insert(body.end(), data.begin(), data.end());
    }
    std::vector<uint8_t> out = {'i', 'c', 'n', 's'};
    putBig32(out, uint32_t(body.size() + 8));
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

const std::vector<uint32_t>& icoSizes() {
    static const std::vector<uint32_t> sizes = {16, 24, 32, 48, 64, 128, 256};
    return sizes;
}

std::vector<uint8_t> makeIco(const Image& image) {
    std::vector<std::vector<uint8_t>> images;
    for (const uint32_t size : icoSizes()) images.push_back(png(image, size));
    std::vector<uint8_t> out;
    putLittle16(out, 0);   // reserved
    putLittle16(out, 1);   // an icon
    putLittle16(out, uint32_t(images.size()));
    uint32_t offset = 6 + 16 * uint32_t(images.size());
    for (size_t i = 0; i < images.size(); ++i) {
        const uint32_t size = icoSizes()[i];
        out.push_back(uint8_t(size >= 256 ? 0 : size));   // 0 means 256
        out.push_back(uint8_t(size >= 256 ? 0 : size));
        out.push_back(0);   // no palette
        out.push_back(0);
        putLittle16(out, 1);   // planes
        putLittle16(out, 32);   // bits per pixel
        putLittle32(out, uint32_t(images[i].size()));
        putLittle32(out, offset);
        offset += uint32_t(images[i].size());
    }
    for (const auto& data : images) out.insert(out.end(), data.begin(), data.end());
    return out;
}

bool embedWindowsIcon(const std::filesystem::path& program, const Image& image, std::string& error) {
#if defined(_WIN32)
    HANDLE update = BeginUpdateResourceW(program.c_str(), FALSE);
    if (!update) {
        error = "can't open its resources (error " + std::to_string(GetLastError()) + ")";
        return false;
    }
    // One RT_ICON per size (PNG data, which Windows reads from Vista on), and the group
    // directory that lists them: GRPICONDIRENTRY is the .ico entry with an ID for the offset.
    std::vector<uint8_t> group;
    putLittle16(group, 0);
    putLittle16(group, 1);
    putLittle16(group, uint32_t(icoSizes().size()));
    WORD id = 1;
    bool ok = true;
    for (const uint32_t size : icoSizes()) {
        std::vector<uint8_t> data = png(image, size);
        ok = ok && UpdateResourceW(update, RT_ICON, MAKEINTRESOURCEW(id), MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL),
                                   data.data(), DWORD(data.size()));
        group.push_back(uint8_t(size >= 256 ? 0 : size));
        group.push_back(uint8_t(size >= 256 ? 0 : size));
        group.push_back(0);
        group.push_back(0);
        putLittle16(group, 1);
        putLittle16(group, 32);
        putLittle32(group, uint32_t(data.size()));
        putLittle16(group, id);
        ++id;
    }
    // ID 1: the first icon group, the one Explorer and SDL (ExtractIcon index 0) take.
    ok = ok && UpdateResourceW(update, RT_GROUP_ICON, MAKEINTRESOURCEW(1), MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL),
                               group.data(), DWORD(group.size()));
    if (!EndUpdateResourceW(update, ok ? FALSE : TRUE) || !ok) {
        error = "writing its resources failed (error " + std::to_string(GetLastError()) + ")";
        return false;
    }
    return true;
#else
    (void)program;
    (void)image;
    error = "only Windows programs hold their icon";
    return false;
#endif
}

}   // namespace shockwave::packaging
