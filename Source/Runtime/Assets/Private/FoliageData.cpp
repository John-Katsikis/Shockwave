// Foliage data: see Assets/FoliageData.h and docs/Foliage.md.
#include <Assets/FoliageData.h>

#include <Core/SafePath.h>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>

namespace shockwave {

namespace fs = std::filesystem;

namespace {

constexpr float kMinDistance = 1.0f, kMaxDistance = 5000.0f;

// Words of a line, a quoted string kept whole (without its quotes); # starts a comment.
bool splitLine(std::string_view line, std::vector<std::string>& out, bool& indented, std::string& error) {
    out.clear();
    indented = !line.empty() && (line[0] == ' ' || line[0] == '\t');
    size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) ++i;
        if (i >= line.size() || line[i] == '#') break;
        if (line[i] == '"') {
            const size_t close = line.find('"', i + 1);
            if (close == std::string_view::npos) {
                error = "a quote isn't closed";
                return false;
            }
            out.emplace_back(line.substr(i + 1, close - i - 1));
            i = close + 1;
            continue;
        }
        size_t j = i;
        while (j < line.size() && line[j] != ' ' && line[j] != '\t') ++j;
        out.emplace_back(line.substr(i, j - i));
        i = j;
    }
    return true;
}

bool number(const std::string& text, float& out) {
    const char* end = text.data() + text.size();
    auto [p, ec] = std::from_chars(text.data(), end, out);
    return ec == std::errc() && p == end && std::isfinite(out);
}

// The shortest text that reads back as the same float.
std::string formatFloat(float v) {
    char text[32];
    for (int digits = 1; digits <= 9; ++digits) {
        std::snprintf(text, sizeof(text), "%.*g", digits, static_cast<double>(v));
        if (std::strtof(text, nullptr) == v &&
            (!std::strchr(text, 'e') || std::fabs(v) >= 1e9f || std::fabs(v) < 1e-4f))
            break;
    }
    return text;
}

bool readBytes(const fs::path& path, std::vector<uint8_t>& bytes) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

bool replaceFile(const fs::path& path, const void* data, size_t size, std::string& error) {
    std::error_code ec;
    if (path.has_parent_path()) fs::create_directories(path.parent_path(), ec);
    fs::path temporary = path;
    temporary += ".saving";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        out.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
        if (!out) {
            error = "can't write " + temporary.generic_string();
            return false;
        }
    }
    fs::rename(temporary, path, ec);
    if (ec) {
        fs::remove(temporary, ec);
        error = "can't replace " + path.generic_string();
        return false;
    }
    return true;
}

void putFloat(std::vector<uint8_t>& out, float v) {
    uint32_t bits;
    std::memcpy(&bits, &v, 4);
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>(bits >> (8 * i)));
}

float getFloat(const uint8_t* p) {
    const uint32_t bits = uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
    float v;
    std::memcpy(&v, &bits, 4);
    return v;
}

}   // namespace

bool isFoliageFile(const fs::path& path) { return path.extension() == ".swfoliage"; }

bool parseFoliage(std::string_view text, FoliageData& foliage, std::string& error) {
    foliage = {};
    int lineNumber = 0;
    bool header = false, seenInstances = false;
    struct Seen {
        bool distance = false, fade = false, shadows = false, wind = false, maxSlope = false, scaleMin = false,
             scaleMax = false;
    };
    std::vector<Seen> seen;
    std::vector<std::string> w;
    auto fail = [&](const std::string& why) {
        error = lineNumber > 0 ? "line " + std::to_string(lineNumber) + ": " + why : why;
        return false;
    };
    size_t pos = 0;
    while (pos <= text.size()) {
        const size_t end = std::min(text.find('\n', pos), text.size());
        std::string_view line = text.substr(pos, end - pos);
        pos = end + 1;
        ++lineNumber;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        std::string why;
        bool indented = false;
        if (!splitLine(line, w, indented, why)) return fail(why);
        if (w.empty()) {
            if (end == text.size()) break;
            continue;
        }
        const size_t count = w.size() - 1;
        const std::string& key = w[0];
        auto typeKey = [&](bool Seen::*flag) {
            if (foliage.types.empty()) return fail(key + " needs a type line above it");
            if (seen.back().*flag)
                return fail(key + " given twice for type " + std::to_string(foliage.types.size() - 1));
            seen.back().*flag = true;
            return true;
        };
        if (!header) {
            if (key != "swfoliage") return fail("the first line must be \"swfoliage 1\" or \"swfoliage 2\"");
            if (w.size() != 2 || (w[1] != "1" && w[1] != "2")) return fail("only swfoliage versions 1 and 2 are known");
            foliage.version = w[1] == "2" ? 2 : 1;
            header = true;
        } else if (key == "instances" && w.back() == "generated" && count != 1) {
            if (foliage.version < 2) return fail("generated needs swfoliage 2");
            if (count != 2 || w[1].empty()) return fail("generated goes after one quoted path");
            if (std::string bad; !checkRelativePath(w[1], bad)) return fail("instances \"" + w[1] + "\": " + bad);
            if (std::ranges::find(foliage.generated, w[1]) != foliage.generated.end())
                return fail("instances \"" + w[1] + "\" given twice");
            foliage.generated.push_back(w[1]);
        } else if (key == "instances") {
            if (seenInstances) return fail("instances given twice");
            seenInstances = true;
            if (count != 1 || w[1].empty()) return fail("instances needs one quoted path");
            foliage.instancesFile = w[1];
        } else if (key == "type") {
            if (count != 1 || w[1].empty()) return fail("type needs one quoted model path");
            if (foliage.types.size() >= kFoliageMaxTypes) return fail("at most 256 types");
            FoliageType type;
            type.model = w[1];
            foliage.types.push_back(type);
            seen.emplace_back();
        } else if (key == "distance") {
            if (!typeKey(&Seen::distance)) return false;
            float v = 0;
            if (count != 1 || !number(w[1], v)) return fail("distance needs one number");
            if (v < kMinDistance || v > kMaxDistance) return fail("distance must be 1 to 5000 metres");
            foliage.types.back().distance = v;
        } else if (key == "fade") {
            if (!typeKey(&Seen::fade)) return false;
            float v = 0;
            if (count != 1 || !number(w[1], v)) return fail("fade needs one number");
            if (v < 0.0f || v > kMaxDistance) return fail("fade must be 0 to 5000 metres");
            foliage.types.back().fade = v;
        } else if (key == "shadows") {
            if (!typeKey(&Seen::shadows)) return false;
            if (count != 1 || (w[1] != "true" && w[1] != "false")) return fail("shadows must be true or false");
            foliage.types.back().shadows = w[1] == "true";
        } else if (key == "wind") {
            if (!typeKey(&Seen::wind)) return false;
            float v = 0;
            if (count != 1 || !number(w[1], v)) return fail("wind needs one number");
            if (v < 0.0f || v > 1.0f) return fail("wind must be 0 to 1");
            foliage.types.back().wind = v;
        } else if (key == "max_slope" || key == "scale_min" || key == "scale_max") {
            if (foliage.version < 2) return fail(key + " needs swfoliage 2");
            bool Seen::*flag = key == "max_slope"   ? &Seen::maxSlope
                               : key == "scale_min" ? &Seen::scaleMin
                                                    : &Seen::scaleMax;
            if (!typeKey(flag)) return false;
            float v = 0;
            if (count != 1 || !number(w[1], v)) return fail(key + " needs one number");
            FoliageType& type = foliage.types.back();
            if (key == "max_slope") {
                if (v < 0.0f || v > 90.0f) return fail("max_slope must be 0 to 90 degrees");
                type.maxSlope = v;
            } else {
                if (v < 0.01f || v > 100.0f) return fail(key + " must be 0.01 to 100");
                (key == "scale_min" ? type.scaleMin : type.scaleMax) = v;
            }
        } else {
            return fail("unknown key " + key);
        }
        if (end == text.size()) break;
    }
    lineNumber = 0;
    if (!header) return fail("empty: the first line must be \"swfoliage 1\" or \"swfoliage 2\"");
    for (size_t i = 0; i < foliage.types.size(); ++i)
        if (foliage.types[i].scaleMin > foliage.types[i].scaleMax)
            return fail("type " + std::to_string(i) + "'s scale_min is above its scale_max");
    if (!seenInstances) return fail("instances is missing");
    if (std::ranges::find(foliage.generated, foliage.instancesFile) != foliage.generated.end())
        return fail("the painted instances' file is a generated one too");
    std::ranges::sort(foliage.generated);
    for (size_t i = 0; i < foliage.types.size(); ++i)
        if (foliage.types[i].fade > foliage.types[i].distance)
            return fail("type " + std::to_string(i) + "'s fade is longer than its distance");
    return true;
}

std::string foliageText(const FoliageData& f) {
    std::string out = "swfoliage " + std::to_string(f.version >= 2 || !f.generated.empty() ? 2 : 1) + "\n";
    out += "instances \"" + f.instancesFile + "\"\n";
    for (const std::string& file : f.generated) out += "instances \"" + file + "\" generated\n";
    for (const FoliageType& t : f.types) {
        out += "type \"" + t.model + "\"\n";
        out += "  distance " + formatFloat(t.distance) + "\n";
        out += "  fade " + formatFloat(t.fade) + "\n";
        out += std::string("  shadows ") + (t.shadows ? "true" : "false") + "\n";
        out += "  wind " + formatFloat(t.wind) + "\n";
        if (f.version >= 2) {
            out += "  max_slope " + formatFloat(t.maxSlope) + "\n";
            out += "  scale_min " + formatFloat(t.scaleMin) + "\n";
            out += "  scale_max " + formatFloat(t.scaleMax) + "\n";
        }
    }
    return out;
}

bool decodeFoliageInstances(
    std::span<const uint8_t> bytes, size_t typeCount, std::vector<FoliageInstance>& instances, std::string& error) {
    if (bytes.size() % kFoliageInstanceBytes != 0) {
        error = "has " + std::to_string(bytes.size()) + " bytes, not a multiple of 24";
        return false;
    }
    const size_t n = bytes.size() / kFoliageInstanceBytes;
    std::vector<FoliageInstance> out(n);
    for (size_t i = 0; i < n; ++i) {
        const uint8_t* p = bytes.data() + i * kFoliageInstanceBytes;
        FoliageInstance& in = out[i];
        in.type = static_cast<uint16_t>(p[0] | (p[1] << 8));
        if (in.type >= typeCount) {
            error = "instance " + std::to_string(i) + " is type " + std::to_string(in.type) + "; there " +
                    (typeCount == 1 ? "is 1 type" : "are " + std::to_string(typeCount) + " types");
            return false;
        }
        in.position = {getFloat(p + 4), getFloat(p + 8), getFloat(p + 12)};
        in.yaw = getFloat(p + 16);
        in.scale = getFloat(p + 20);
        if (!std::isfinite(in.position.x) || !std::isfinite(in.position.y) || !std::isfinite(in.position.z) ||
            !std::isfinite(in.yaw) || !std::isfinite(in.scale)) {
            error = "instance " + std::to_string(i) + " isn't a finite number";
            return false;
        }
        in.random = foliageRandom(static_cast<uint32_t>(i));
    }
    instances = std::move(out);
    return true;
}

std::vector<uint8_t> encodeFoliageInstances(std::span<const FoliageInstance> instances) {
    std::vector<uint8_t> out;
    out.reserve(instances.size() * kFoliageInstanceBytes);
    for (const FoliageInstance& in : instances) {
        out.push_back(static_cast<uint8_t>(in.type & 0xff));
        out.push_back(static_cast<uint8_t>(in.type >> 8));
        out.push_back(0);
        out.push_back(0);
        putFloat(out, in.position.x);
        putFloat(out, in.position.y);
        putFloat(out, in.position.z);
        putFloat(out, in.yaw);
        putFloat(out, in.scale);
    }
    return out;
}

bool readFoliage(const fs::path& file, const fs::path& content, FoliageData& foliage, std::string& error) {
    std::vector<uint8_t> bytes;
    if (!readBytes(file, bytes)) {
        error = "can't open " + file.generic_string();
        return false;
    }
    FoliageData next;
    if (!parseFoliage(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), next, error))
        return false;
    for (size_t source = 0; source <= next.generated.size(); ++source) {
        const std::string& name = source == 0 ? next.instancesFile : next.generated[source - 1];
        std::vector<uint8_t> raw;
        if (!readBytes(content / name, raw)) {
            error = "the instances file " + name + " is missing";
            return false;
        }
        std::vector<FoliageInstance> read;
        if (!decodeFoliageInstances(raw, next.types.size(), read, error)) {
            error = "the instances file " + name + " " + error;
            return false;
        }
        for (FoliageInstance& in : read) in.source = static_cast<uint16_t>(source);
        next.instances.insert(next.instances.end(), read.begin(), read.end());
    }
    sortFoliage(next);
    foliage = std::move(next);
    return true;
}

bool writeFoliage(const fs::path& file, const fs::path& content, const FoliageData& foliage, std::string& error) {
    if (foliage.instancesFile.empty()) {
        error = "the foliage names no instances file";
        return false;
    }
    for (const FoliageInstance& in : foliage.instances)
        if (in.type >= foliage.types.size()) {
            error = "an instance is type " + std::to_string(in.type) + " of " + std::to_string(foliage.types.size());
            return false;
        }
    std::vector<std::vector<FoliageInstance>> files(foliage.generated.size() + 1);
    for (const FoliageInstance& in : foliage.instances)
        if (in.source < files.size()) files[in.source].push_back(in);
    for (size_t source = 0; source < files.size(); ++source) {
        const std::vector<uint8_t> raw = encodeFoliageInstances(files[source]);
        const fs::path to = content / (source == 0 ? foliage.instancesFile : foliage.generated[source - 1]);
        std::vector<uint8_t> there;
        if (source > 0 && readBytes(to, there) && there == raw) continue;
        if (!replaceFile(to, raw.data(), raw.size(), error)) return false;
    }
    FoliageData old;
    std::vector<uint8_t> bytes;
    std::string ignored;
    if (readBytes(file, bytes))
        parseFoliage(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), old, ignored);
    const std::string text = foliageText(foliage);
    if (!replaceFile(file, text.data(), text.size(), error)) return false;
    // Only files named as a volume's are ours to delete, whatever an edited header says.
    for (const std::string& name : old.generated) {
        std::error_code ec;
        if (std::ranges::find(foliage.generated, name) == foliage.generated.end() && name != foliage.instancesFile &&
            !generatedFoliageVolume(name).empty())
            fs::remove(content / name, ec);
    }
    return true;
}

void sortFoliage(FoliageData& f) {
    auto cellOf = [](const FoliageInstance& in) {
        return glm::ivec2(
            int(std::floor(in.position.x / kFoliageCellMetres)), int(std::floor(in.position.z / kFoliageCellMetres)));
    };
    // A total order (type, cell, then the values themselves), so the same instances always
    // end up in the same order, however they were added.
    std::stable_sort(f.instances.begin(), f.instances.end(), [&](const FoliageInstance& a, const FoliageInstance& b) {
        if (a.type != b.type) return a.type < b.type;
        const glm::ivec2 ca = cellOf(a), cb = cellOf(b);
        if (ca.y != cb.y) return ca.y < cb.y;
        if (ca.x != cb.x) return ca.x < cb.x;
        return foliageValueLess(a, b);
    });
    f.cells.clear();
    for (uint32_t i = 0; i < f.instances.size(); ++i) {
        const FoliageInstance& in = f.instances[i];
        const glm::ivec2 c = cellOf(in);
        if (f.cells.empty() || f.cells.back().type != in.type || f.cells.back().coord != c) {
            FoliageCell cell;
            cell.type = in.type;
            cell.coord = c;
            cell.first = i;
            cell.bounds = {in.position, in.position};
            f.cells.push_back(cell);
        }
        FoliageCell& cell = f.cells.back();
        ++cell.count;
        cell.maxScale = std::max(cell.maxScale, std::abs(in.scale));
        cell.bounds.min = glm::min(cell.bounds.min, in.position);
        cell.bounds.max = glm::max(cell.bounds.max, in.position);
    }
}

float foliageRandom(uint32_t index) {
    // A 32-bit integer hash (lowbias32), to 0..1 with 24 bits.
    uint32_t x = index + 0x9e3779b9u;
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return float(x >> 8) / float(1u << 24);
}

float foliageFade(float distance, float maxDistance, float fade) {
    if (distance >= maxDistance) return 1.0f;
    if (!(fade > 0.0f)) return 0.0f;
    return std::clamp((distance - (maxDistance - fade)) / fade, 0.0f, 1.0f);
}

glm::mat4 foliageMatrix(const FoliageInstance& in) {
    // translate * rotate(yaw, +Y) * scale, written out: it runs for every instance drawn.
    const float c = std::cos(in.yaw) * in.scale, s = std::sin(in.yaw) * in.scale;
    return glm::mat4(
        glm::vec4(c, 0.0f, -s, 0.0f), glm::vec4(0.0f, in.scale, 0.0f, 0.0f), glm::vec4(s, 0.0f, c, 0.0f),
        glm::vec4(in.position, 1.0f));
}

float foliageCellDistance(const FoliageCell& cell, const glm::vec3& point) {
    const glm::vec3 nearest = glm::clamp(point, cell.bounds.min, cell.bounds.max);
    return glm::length(point - nearest);
}

bool foliageValueLess(const FoliageInstance& a, const FoliageInstance& b) {
    if (a.type != b.type) return a.type < b.type;
    if (a.position.z != b.position.z) return a.position.z < b.position.z;
    if (a.position.x != b.position.x) return a.position.x < b.position.x;
    if (a.position.y != b.position.y) return a.position.y < b.position.y;
    if (a.yaw != b.yaw) return a.yaw < b.yaw;
    if (a.scale != b.scale) return a.scale < b.scale;
    return a.source < b.source;
}

bool foliageSameValue(const FoliageInstance& a, const FoliageInstance& b) {
    return !foliageValueLess(a, b) && !foliageValueLess(b, a);
}

void renumberFoliage(FoliageData& f) {
    std::vector<uint32_t> next(f.generated.size() + 1);   // each file counts its own
    for (FoliageInstance& in : f.instances)
        if (in.source < next.size()) in.random = foliageRandom(next[in.source]++);
}

void finishFoliageEdit(FoliageData& f) {
    if (f.version < 2) f.version = 2;
    sortFoliage(f);
    renumberFoliage(f);
}

std::string generatedFoliageFile(const FoliageData& f, std::string_view volume) {
    return fs::path(f.instancesFile).replace_extension().generic_string() + "." + std::string(volume) + ".instances";
}

std::string generatedFoliageVolume(std::string_view file) {
    constexpr std::string_view kEnd = ".instances";
    if (!file.ends_with(kEnd)) return {};
    file.remove_suffix(kEnd.size());
    const size_t name = file.find_last_of('/') == std::string_view::npos ? 0 : file.find_last_of('/') + 1;
    const size_t dot = file.find_last_of('.');
    if (dot == std::string_view::npos || dot <= name) return {};
    return std::string(file.substr(dot + 1));
}

size_t generatedFoliageCount(const FoliageData& f, std::string_view volume) {
    size_t count = 0;
    for (size_t g = 0; g < f.generated.size(); ++g)
        if (generatedFoliageVolume(f.generated[g]) == volume)
            count += static_cast<size_t>(
                std::ranges::count_if(f.instances, [&](const FoliageInstance& in) { return in.source == g + 1; }));
    return count;
}

bool setGeneratedFoliage(FoliageData& f, std::string_view volume, std::vector<FoliageInstance> instances) {
    if (volume.empty()) return false;
    const FoliageData before = f;
    std::vector<std::string> files;
    for (const std::string& file : f.generated)
        if (generatedFoliageVolume(file) != volume) files.push_back(file);
    const std::string own = generatedFoliageFile(f, volume);
    if (!instances.empty()) files.push_back(own);
    std::ranges::sort(files);
    // The files may have moved up or down the list: 0 for the ones that went.
    const auto placeOf = [&](const std::string& file) {
        const auto it = std::ranges::find(files, file);
        return it == files.end() ? uint16_t(0) : static_cast<uint16_t>(it - files.begin() + 1);
    };
    std::vector<uint16_t> moved{0};
    for (const std::string& file : f.generated)
        moved.push_back(generatedFoliageVolume(file) == volume ? uint16_t(0) : placeOf(file));
    std::erase_if(f.instances, [&](FoliageInstance& in) {
        if (in.source == 0) return false;
        in.source = in.source < moved.size() ? moved[in.source] : uint16_t(0);
        return in.source == 0;
    });
    for (FoliageInstance& in : instances) in.source = placeOf(own);
    f.instances.insert(f.instances.end(), instances.begin(), instances.end());
    f.generated = std::move(files);
    finishFoliageEdit(f);
    return f.generated != before.generated || f.instances != before.instances;
}

namespace {

// A small, fixed sequence (splitmix64): the same numbers for the same seed on every machine.
struct Sequence {
    uint64_t state;
    explicit Sequence(uint64_t seed) : state(seed) {}
    uint64_t next() {
        uint64_t z = (state += 0x9e3779b97f4a7c15ull);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
        return z ^ (z >> 31);
    }
    float unit() { return float(next() >> 40) / float(1ull << 24); }   // 0..1
};

bool insideCircle(const glm::vec3& p, glm::vec2 centre, float radius) {
    const glm::vec2 d = glm::vec2(p.x, p.z) - centre;
    return glm::dot(d, d) <= radius * radius;
}

}   // namespace

size_t scatterFoliage(FoliageData& f, const FoliagePaint& paint, const FoliageGround& ground) {
    if (paint.type >= f.types.size() || !(paint.radius > 0.0f) || !(paint.density > 0.0f) || !ground) return 0;
    const FoliageType& type = f.types[paint.type];
    size_t existing = 0;
    for (const FoliageInstance& in : f.instances)
        if (in.type == paint.type && insideCircle(in.position, paint.centre, paint.radius)) ++existing;
    const double area = 3.14159265358979 * double(paint.radius) * double(paint.radius);
    const auto target = static_cast<size_t>(std::llround(double(paint.density) * area));
    if (target <= existing) return 0;
    const size_t need = target - existing;
    Sequence random(paint.seed);
    const float cosLimit = std::cos(glm::radians(std::clamp(type.maxSlope, 0.0f, 90.0f)));
    size_t added = 0;
    for (size_t i = 0; i < need; ++i) {
        // A point spread evenly over the disc.
        const float r = paint.radius * std::sqrt(random.unit());
        const float a = 6.2831853f * random.unit();
        const float yaw = 6.2831853f * random.unit();
        const float s = type.scaleMin + (type.scaleMax - type.scaleMin) * random.unit();
        const glm::vec2 xz = paint.centre + r * glm::vec2(std::cos(a), std::sin(a));
        glm::vec3 point, normal;
        if (!ground(xz, point, normal)) continue;
        const float length = glm::length(normal);
        if (!(length > 0.0f) || normal.y / length < cosLimit - 1e-6f) continue;   // too steep
        FoliageInstance in;
        in.type = paint.type;
        in.position = point;
        in.yaw = yaw;
        in.scale = s;
        f.instances.push_back(in);
        ++added;
    }
    return added;
}

size_t eraseFoliage(FoliageData& f, glm::vec2 centre, float radius, uint16_t type) {
    const size_t before = f.instances.size();
    std::erase_if(f.instances, [&](const FoliageInstance& in) {
        return in.source == 0 && in.type == type && insideCircle(in.position, centre, radius);
    });
    return before - f.instances.size();
}

size_t redropFoliage(
    FoliageData& f, glm::vec2 low, glm::vec2 high, const std::function<bool(glm::vec2, float&)>& before,
    const std::function<bool(glm::vec2, float&)>& after, float tolerance) {
    size_t moved = 0;
    for (FoliageInstance& in : f.instances) {
        if (in.source != 0) continue;   // its volume is out of date and makes it again
        if (in.position.x < low.x || in.position.x > high.x || in.position.z < low.y || in.position.z > high.y)
            continue;
        const glm::vec2 xz(in.position.x, in.position.z);
        float was = 0.0f, now = 0.0f;
        if (!before(xz, was) || std::abs(in.position.y - was) > tolerance || !after(xz, now)) continue;
        if (in.position.y != now) {
            in.position.y = now;
            ++moved;
        }
    }
    return moved;
}

FoliageEdit makeFoliageEdit(std::string asset, const FoliageData& before, const FoliageData& after) {
    FoliageEdit edit;
    edit.asset = std::move(asset);
    std::vector<FoliageInstance> a = before.instances, b = after.instances;
    std::sort(a.begin(), a.end(), foliageValueLess);
    std::sort(b.begin(), b.end(), foliageValueLess);
    std::set_difference(a.begin(), a.end(), b.begin(), b.end(), std::back_inserter(edit.removed), foliageValueLess);
    std::set_difference(b.begin(), b.end(), a.begin(), a.end(), std::back_inserter(edit.added), foliageValueLess);
    if (before.types != after.types || before.version != after.version || before.instancesFile != after.instancesFile ||
        before.generated != after.generated) {
        edit.layout = true;
        edit.headerBefore = before;
        edit.headerBefore.instances.clear();
        edit.headerBefore.cells.clear();
        edit.headerAfter = after;
        edit.headerAfter.instances.clear();
        edit.headerAfter.cells.clear();
    }
    return edit;
}

void applyFoliageEdit(FoliageData& f, const FoliageEdit& edit, bool redo) {
    const std::vector<FoliageInstance>& gone = redo ? edit.removed : edit.added;
    const std::vector<FoliageInstance>& back = redo ? edit.added : edit.removed;
    if (edit.layout) {
        const FoliageData& header = redo ? edit.headerAfter : edit.headerBefore;
        f.types = header.types;
        f.version = header.version;
        f.instancesFile = header.instancesFile;
        f.generated = header.generated;
    }
    std::vector<FoliageInstance> sorted = f.instances;
    std::sort(sorted.begin(), sorted.end(), foliageValueLess);
    std::vector<FoliageInstance> kept;
    kept.reserve(sorted.size() + back.size());
    std::set_difference(
        sorted.begin(), sorted.end(), gone.begin(), gone.end(), std::back_inserter(kept), foliageValueLess);
    kept.insert(kept.end(), back.begin(), back.end());
    f.instances = std::move(kept);
    std::erase_if(f.instances, [&](const FoliageInstance& in) { return in.type >= f.types.size(); });
    sortFoliage(f);
    renumberFoliage(f);
}

}   // namespace shockwave
