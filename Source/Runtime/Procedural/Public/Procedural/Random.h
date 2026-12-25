#pragma once

// The only randomness procedural graphs use (docs/Procedural.md, "Same seed, same result").
// Never rand(), std::uniform_*_distribution or std::hash here: their results differ between
// standard libraries. PcgTest pins these functions' outputs, so a change can't silently
// alter every level.

#include <glm/glm.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace shockwave {

// O'Neill's PCG32 (XSH-RR): 64 bits of state, 32 out.
class Pcg32 {
public:
    explicit Pcg32(uint64_t seed, uint64_t stream = 54) : m_increment((stream << 1u) | 1u) {
        next();
        m_state += seed;
        next();
    }
    uint32_t next() {
        const uint64_t old = m_state;
        m_state = old * 6364136223846793005ull + m_increment;
        const auto x = static_cast<uint32_t>(((old >> 18u) ^ old) >> 27u);
        const auto r = static_cast<uint32_t>(old >> 59u);
        return (x >> r) | (x << ((32u - r) & 31u));
    }
    float unit() { return static_cast<float>(next() >> 8u) * (1.0f / 16777216.0f); }   // 0 <= x < 1
    float range(float a, float b) { return a + (b - a) * unit(); }
    glm::vec3 inBox(const glm::vec3& min, const glm::vec3& max) {
        const float x = range(min.x, max.x), y = range(min.y, max.y), z = range(min.z, max.z);
        return {x, y, z};
    }

private:
    uint64_t m_state = 0, m_increment;
};

// 64-bit FNV-1a over bytes; numbers go in low byte first, whatever the machine.
class PcgHash {
public:
    PcgHash& bytes(const void* data, size_t size) {
        const auto* p = static_cast<const unsigned char*>(data);
        for (size_t i = 0; i < size; ++i) m_value = (m_value ^ p[i]) * 1099511628211ull;
        return *this;
    }
    // With its length, so "ab" then "c" isn't "a" then "bc".
    PcgHash& text(std::string_view s) { return number(s.size()).bytes(s.data(), s.size()); }
    PcgHash& number(uint64_t n) {
        for (int i = 0; i < 8; ++i) {
            const auto b = static_cast<unsigned char>(n >> (8 * i));
            bytes(&b, 1);
        }
        return *this;
    }
    uint64_t value() const { return m_value; }

private:
    uint64_t m_value = 14695981039346656037ull;
};

// The seed of a point a node makes here: the position counts to the millimetre. key is the
// node's (PcgProgram::Step::key), so two nodes making points in one place differ.
uint32_t pcgPointSeed(uint32_t graphSeed, uint64_t key, const glm::vec3& position);
uint32_t pcgNodeSeed(uint32_t graphSeed, uint64_t key);

// Noise with a permutation table shuffled by its seed. Everything returns 0..1.
class PcgNoise {
public:
    explicit PcgNoise(uint32_t seed);
    float value(const glm::vec2& p) const;
    float value(const glm::vec3& p) const;
    float gradient(const glm::vec2& p) const;   // Perlin's
    float gradient(const glm::vec3& p) const;

    // octaves (1 to 8) summed, each at twice the frequency and half the strength.
    template <class P>
    float fractal(P p, int octaves, bool gradientNoise = true) const {
        octaves = octaves < 1 ? 1 : octaves > 8 ? 8 : octaves;
        float sum = 0.0f, total = 0.0f, gain = 1.0f;
        for (int i = 0; i < octaves; ++i) {
            sum += gain * (gradientNoise ? gradient(p) : value(p));
            total += gain;
            gain *= 0.5f;
            p *= 2.0f;
        }
        return sum / total;
    }

private:
    uint32_t at(int x, int y) const { return m_table[(m_table[x & 255] + uint32_t(y & 255)) & 255u]; }
    uint32_t at(int x, int y, int z) const { return m_table[(at(x, y) + uint32_t(z & 255)) & 255u]; }
    std::array<uint8_t, 256> m_table{};
};

}   // namespace shockwave
