#include <Procedural/Random.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace shockwave {

namespace {
uint32_t fold(uint64_t hash) { return static_cast<uint32_t>(hash ^ (hash >> 32u)); }

// A whole number to the table's 0..255, without overflowing for far away positions.
int wrap(float whole) { return static_cast<int>(whole - 256.0f * std::floor(whole / 256.0f)) & 255; }

float smooth(float t) { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); }

float mix(float a, float b, float t) { return a + (b - a) * t; }

float slope(uint32_t hash, float x, float y) {
    // The four diagonals and the four axes, near enough the same length.
    constexpr float kDiagonal = 0.70710678f;
    switch (hash & 7u) {
    case 0: return (x + y) * kDiagonal;
    case 1: return (x - y) * kDiagonal;
    case 2: return (y - x) * kDiagonal;
    case 3: return (-x - y) * kDiagonal;
    case 4: return x;
    case 5: return -x;
    case 6: return y;
    default: return -y;
    }
}

float slope(uint32_t hash, float x, float y, float z) {
    // Perlin's improved noise: the middles of a cube's edges.
    const uint32_t h = hash & 15u;
    const float u = h < 8u ? x : y;
    const float v = h < 4u ? y : (h == 12u || h == 14u) ? x : z;
    return ((h & 1u) ? -u : u) + ((h & 2u) ? -v : v);
}

float unit(uint8_t hash) { return static_cast<float>(hash) / 255.0f; }
}   // namespace

uint32_t pcgPointSeed(uint32_t graphSeed, uint64_t key, const glm::vec3& position) {
    PcgHash hash;
    hash.number(graphSeed).number(key);
    for (int axis = 0; axis < 3; ++axis)
        hash.number(static_cast<uint64_t>(static_cast<int64_t>(std::llround(double(position[axis]) * 1000.0))));
    return fold(hash.value());
}

uint32_t pcgNodeSeed(uint32_t graphSeed, uint64_t key) {
    return fold(PcgHash().text("node").number(graphSeed).number(key).value());
}

PcgNoise::PcgNoise(uint32_t seed) {
    for (size_t i = 0; i < m_table.size(); ++i) m_table[i] = static_cast<uint8_t>(i);
    Pcg32 random(seed);
    for (uint32_t i = 255; i > 0; --i) std::swap(m_table[i], m_table[random.next() % (i + 1)]);
}

float PcgNoise::value(const glm::vec2& p) const {
    const float fx = std::floor(p.x), fy = std::floor(p.y);
    const int x = wrap(fx), y = wrap(fy);
    const float u = smooth(p.x - fx), v = smooth(p.y - fy);
    auto corner = [&](int dx, int dy) { return unit(m_table[at(x + dx, y + dy)]); };
    return mix(mix(corner(0, 0), corner(1, 0), u), mix(corner(0, 1), corner(1, 1), u), v);
}

float PcgNoise::value(const glm::vec3& p) const {
    const float fx = std::floor(p.x), fy = std::floor(p.y), fz = std::floor(p.z);
    const int x = wrap(fx), y = wrap(fy), z = wrap(fz);
    const float u = smooth(p.x - fx), v = smooth(p.y - fy), w = smooth(p.z - fz);
    auto corner = [&](int dx, int dy, int dz) { return unit(m_table[at(x + dx, y + dy, z + dz)]); };
    auto layer = [&](int dz) {
        return mix(mix(corner(0, 0, dz), corner(1, 0, dz), u), mix(corner(0, 1, dz), corner(1, 1, dz), u), v);
    };
    return mix(layer(0), layer(1), w);
}

float PcgNoise::gradient(const glm::vec2& p) const {
    const float fx = std::floor(p.x), fy = std::floor(p.y);
    const int x = wrap(fx), y = wrap(fy);
    const float dx = p.x - fx, dy = p.y - fy;
    const float u = smooth(dx), v = smooth(dy);
    auto corner = [&](int i, int j) {
        return slope(m_table[at(x + i, y + j)], dx - static_cast<float>(i), dy - static_cast<float>(j));
    };
    const float n = mix(mix(corner(0, 0), corner(1, 0), u), mix(corner(0, 1), corner(1, 1), u), v);
    return std::clamp(0.5f + n * 0.70710678f, 0.0f, 1.0f);   // n reaches +-0.7071
}

float PcgNoise::gradient(const glm::vec3& p) const {
    const float fx = std::floor(p.x), fy = std::floor(p.y), fz = std::floor(p.z);
    const int x = wrap(fx), y = wrap(fy), z = wrap(fz);
    const float dx = p.x - fx, dy = p.y - fy, dz = p.z - fz;
    const float u = smooth(dx), v = smooth(dy), w = smooth(dz);
    auto corner = [&](int i, int j, int k) {
        return slope(
            m_table[at(x + i, y + j, z + k)], dx - static_cast<float>(i), dy - static_cast<float>(j),
            dz - static_cast<float>(k));
    };
    auto layer = [&](int k) {
        return mix(mix(corner(0, 0, k), corner(1, 0, k), u), mix(corner(0, 1, k), corner(1, 1, k), u), v);
    };
    return std::clamp(0.5f + 0.5f * mix(layer(0), layer(1), w), 0.0f, 1.0f);
}

}   // namespace shockwave
