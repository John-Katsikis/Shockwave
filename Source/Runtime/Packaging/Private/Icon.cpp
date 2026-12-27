// A game's icon in each platform's own formats (Packaging/Icon.h).
#include <Packaging/Icon.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>

#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#endif

// Static, so they never clash with the copies other modules build.
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wsign-compare"
#endif
#include <stb_image.h>
#include <stb_image_write.h>
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace shockwave::packaging {

namespace fs = std::filesystem;

namespace {

void put16(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(uint8_t(v));
    out.push_back(uint8_t(v >> 8));
}
void put32(std::vector<uint8_t>& out, uint32_t v) {
    put16(out, v & 0xffff);
    put16(out, v >> 16);
}
void put32be(std::vector<uint8_t>& out, uint32_t v) {
    for (int shift = 24; shift >= 0; shift -= 8) out.push_back(uint8_t(v >> shift));
}

// One pixel's channels, premultiplied, as floats: averaging keeps edges from going dark.
struct Pixel {
    float r = 0, g = 0, b = 0, a = 0;
};
Pixel read(const IconImage& icon, int x, int y) {
    const uint8_t* p = &icon.rgba[(size_t(y) * icon.size + x) * 4];
    const float a = p[3] / 255.0f;
    return {p[0] / 255.0f * a, p[1] / 255.0f * a, p[2] / 255.0f * a, a};
}
void write(IconImage& icon, int x, int y, const Pixel& px) {
    uint8_t* p = &icon.rgba[(size_t(y) * icon.size + x) * 4];
    auto byte = [](float v) { return uint8_t(std::clamp(std::lround(v * 255.0f), 0L, 255L)); };
    const float a = px.a;
    p[0] = a > 0 ? byte(px.r / a) : 0;
    p[1] = a > 0 ? byte(px.g / a) : 0;
    p[2] = a > 0 ? byte(px.b / a) : 0;
    p[3] = byte(a);
}

void appendBytes(void* context, void* data, int size) {
    auto* out = static_cast<std::vector<uint8_t>*>(context);
    const auto* bytes = static_cast<const uint8_t*>(data);
    out->insert(out->end(), bytes, bytes + size);
}

// A 32-bit bottom-up BGRA bitmap and, for .ico entries, the 1-bit mask after it.
std::vector<uint8_t> dib(const IconImage& icon, bool mask) {
    std::vector<uint8_t> out;
    const int n = icon.size;
    put32(out, 40);
    put32(out, uint32_t(n));
    put32(out, uint32_t(mask ? n * 2 : n));
    put16(out, 1);
    put16(out, 32);
    put32(out, 0);   // BI_RGB
    put32(out, 0);
    put32(out, 0);
    put32(out, 0);
    put32(out, 0);
    put32(out, 0);
    for (int y = n - 1; y >= 0; --y)
        for (int x = 0; x < n; ++x) {
            const uint8_t* p = &icon.rgba[(size_t(y) * n + x) * 4];
            out.insert(out.end(), {p[2], p[1], p[0], p[3]});
        }
    if (mask) {
        const int rowBytes = (n + 31) / 32 * 4;   // all zero: alpha decides
        out.insert(out.end(), size_t(rowBytes) * n, 0);
    }
    return out;
}

}   // namespace

bool loadIcon(const fs::path& png, IconImage& out, std::string& error) {
    std::ifstream in(png, std::ios::binary);
    if (!in) {
        error = "can't open " + png.string();
        return false;
    }
    const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    int w = 0, h = 0, channels = 0;
    stbi_uc* pixels = stbi_load_from_memory(bytes.data(), int(bytes.size()), &w, &h, &channels, 4);
    if (!pixels) {
        error = png.filename().string() + " isn't a PNG picture (" + stbi_failure_reason() + ")";
        return false;
    }
    if (std::min(w, h) < kIconMinimumSize || std::max(w, h) > 4096) {
        stbi_image_free(pixels);
        error = png.filename().string() + " is " + std::to_string(w) + "x" + std::to_string(h) + "; an icon needs " +
                std::to_string(kIconMinimumSize) + " to 4096 pixels a side (" + std::to_string(kIconSuggestedSize) +
                "x" + std::to_string(kIconSuggestedSize) + " looks best)";
        return false;
    }
    IconImage icon;
    icon.size = std::max(w, h);
    icon.rgba.assign(size_t(icon.size) * icon.size * 4, 0);
    const int ox = (icon.size - w) / 2, oy = (icon.size - h) / 2;
    for (int y = 0; y < h; ++y)
        std::memcpy(&icon.rgba[(size_t(y + oy) * icon.size + ox) * 4], pixels + size_t(y) * w * 4, size_t(w) * 4);
    stbi_image_free(pixels);
    out = std::move(icon);
    error.clear();
    return true;
}

IconImage resizeIcon(const IconImage& icon, int size) {
    if (size == icon.size) return icon;
    IconImage out;
    out.size = size;
    out.rgba.assign(size_t(size) * size * 4, 0);
    const float scale = float(icon.size) / float(size);
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            Pixel sum;
            if (scale >= 1.0f) {
                // Average every source pixel the target pixel covers, weighted by coverage.
                const float x0 = x * scale, x1 = x0 + scale, y0 = y * scale, y1 = y0 + scale;
                float weight = 0;
                for (int sy = int(y0); sy < std::min(int(std::ceil(y1)), icon.size); ++sy)
                    for (int sx = int(x0); sx < std::min(int(std::ceil(x1)), icon.size); ++sx) {
                        const float w = (std::min(x1, sx + 1.0f) - std::max(x0, float(sx))) *
                                        (std::min(y1, sy + 1.0f) - std::max(y0, float(sy)));
                        const Pixel p = read(icon, sx, sy);
                        sum.r += p.r * w, sum.g += p.g * w, sum.b += p.b * w, sum.a += p.a * w;
                        weight += w;
                    }
                if (weight > 0) sum.r /= weight, sum.g /= weight, sum.b /= weight, sum.a /= weight;
            } else {
                // Bilinear between the four nearest source pixels.
                const float fx = std::clamp((x + 0.5f) * scale - 0.5f, 0.0f, float(icon.size - 1));
                const float fy = std::clamp((y + 0.5f) * scale - 0.5f, 0.0f, float(icon.size - 1));
                const int ix = std::min(int(fx), icon.size - 2 < 0 ? 0 : icon.size - 2);
                const int iy = std::min(int(fy), icon.size - 2 < 0 ? 0 : icon.size - 2);
                const float tx = fx - ix, ty = fy - iy;
                const int jx = std::min(ix + 1, icon.size - 1), jy = std::min(iy + 1, icon.size - 1);
                const Pixel a = read(icon, ix, iy), b = read(icon, jx, iy), c = read(icon, ix, jy),
                            d = read(icon, jx, jy);
                auto mix = [&](float pa, float pb, float pc, float pd) {
                    return (pa * (1 - tx) + pb * tx) * (1 - ty) + (pc * (1 - tx) + pd * tx) * ty;
                };
                sum = {
                    mix(a.r, b.r, c.r, d.r), mix(a.g, b.g, c.g, d.g), mix(a.b, b.b, c.b, d.b), mix(a.a, b.a, c.a, d.a)};
            }
            write(out, x, y, sum);
        }
    return out;
}

std::vector<uint8_t> iconPng(const IconImage& icon, int size) {
    const IconImage sized = resizeIcon(icon, size);
    std::vector<uint8_t> out;
    stbi_write_png_to_func(appendBytes, &out, sized.size, sized.size, 4, sized.rgba.data(), sized.size * 4);
    return out;
}

std::vector<uint8_t> iconBmp(const IconImage& icon, int size) {
    const std::vector<uint8_t> bitmap = dib(resizeIcon(icon, size), false);
    std::vector<uint8_t> out;
    out.push_back('B');
    out.push_back('M');
    put32(out, uint32_t(14 + bitmap.size()));
    put32(out, 0);
    put32(out, 14 + 40);
    out.insert(out.end(), bitmap.begin(), bitmap.end());
    return out;
}

namespace {

struct IcoEntry {
    int size;
    std::vector<uint8_t> data;
};

std::vector<IcoEntry> icoEntries(const IconImage& icon) {
    std::vector<IcoEntry> entries;
    for (const int size : {16, 24, 32, 48, 64, 128}) entries.push_back({size, dib(resizeIcon(icon, size), true)});
    entries.push_back({256, iconPng(icon, 256)});
    return entries;
}

// The 14-byte (.ico, offset) or 16-byte (group resource, ID) directory entry.
void icoDirectoryEntry(std::vector<uint8_t>& out, const IcoEntry& entry) {
    out.push_back(uint8_t(entry.size >= 256 ? 0 : entry.size));
    out.push_back(uint8_t(entry.size >= 256 ? 0 : entry.size));
    out.push_back(0);   // no palette
    out.push_back(0);
    put16(out, 1);   // planes
    put16(out, 32);   // bits a pixel
    put32(out, uint32_t(entry.data.size()));
}

}   // namespace

std::vector<uint8_t> iconIco(const IconImage& icon) {
    const std::vector<IcoEntry> entries = icoEntries(icon);
    std::vector<uint8_t> out;
    put16(out, 0);
    put16(out, 1);   // icon
    put16(out, uint16_t(entries.size()));
    uint32_t offset = uint32_t(6 + 16 * entries.size());
    for (const IcoEntry& entry : entries) {
        icoDirectoryEntry(out, entry);
        put32(out, offset);
        offset += uint32_t(entry.data.size());
    }
    for (const IcoEntry& entry : entries) out.insert(out.end(), entry.data.begin(), entry.data.end());
    return out;
}

std::vector<uint8_t> iconIcns(const IconImage& icon) {
    // PNG entries macOS reads since 10.7: icp4 16, icp5 32, ic07 128, ic08 256, ic09 512,
    // ic10 1024 (512 at 2x).
    const struct {
        const char* type;
        int size;
    } kinds[] = {{"icp4", 16}, {"icp5", 32}, {"ic07", 128}, {"ic08", 256}, {"ic09", 512}, {"ic10", 1024}};
    std::vector<uint8_t> body;
    for (const auto& kind : kinds) {
        const std::vector<uint8_t> png = iconPng(icon, kind.size);
        body.insert(body.end(), kind.type, kind.type + 4);
        put32be(body, uint32_t(8 + png.size()));
        body.insert(body.end(), png.begin(), png.end());
    }
    std::vector<uint8_t> out = {'i', 'c', 'n', 's'};
    put32be(out, uint32_t(8 + body.size()));
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

bool embedWindowsIcon(const fs::path& program, const IconImage& icon, std::string& error) {
#if defined(_WIN32)
    const std::vector<IcoEntry> entries = icoEntries(icon);
    HANDLE update = BeginUpdateResourceW(program.wstring().c_str(), FALSE);
    if (!update) {
        error = "can't open " + program.filename().string() + " to add its icon (error " +
                std::to_string(GetLastError()) + ")";
        return false;
    }
    constexpr WORD kLanguage = MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL);
    std::vector<uint8_t> group;
    put16(group, 0);
    put16(group, 1);
    put16(group, uint16_t(entries.size()));
    bool ok = true;
    for (size_t i = 0; i < entries.size() && ok; ++i) {
        const WORD id = WORD(i + 1);
        ok = UpdateResourceW(
                 update, MAKEINTRESOURCEW(3) /* RT_ICON */, MAKEINTRESOURCEW(id), kLanguage,
                 const_cast<uint8_t*>(entries[i].data.data()), DWORD(entries[i].data.size())) != 0;
        icoDirectoryEntry(group, entries[i]);
        put16(group, id);
    }
    // ID 1 is the group Explorer shows: the lowest-numbered icon group.
    ok = ok && UpdateResourceW(
                   update, MAKEINTRESOURCEW(14) /* RT_GROUP_ICON */, MAKEINTRESOURCEW(1), kLanguage, group.data(),
                   DWORD(group.size())) != 0;
    const DWORD failure = ok ? 0 : GetLastError();
    if (!EndUpdateResourceW(update, ok ? FALSE : TRUE) || !ok) {
        error = "can't add the icon to " + program.filename().string() + " (error " +
                std::to_string(ok ? GetLastError() : failure) + ")";
        return false;
    }
    error.clear();
    return true;
#else
    (void)icon;
    error = "icons are put into Windows programs only on Windows (" + program.filename().string() + ")";
    return false;
#endif
}

}   // namespace shockwave::packaging
