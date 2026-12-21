#include <Engine/World.h>

#include <atomic>
#include <mutex>
#include <string>
#include <unordered_map>

namespace shockwave {

namespace detail {
uint32_t nextComponentId() {
    static std::atomic<uint32_t> next{0};
    return next.fetch_add(1, std::memory_order_relaxed);
}

uint32_t componentIdFor(const char* typeName) {
    static std::mutex mutex;
    static std::unordered_map<std::string, uint32_t> ids;
    std::lock_guard lock(mutex);
    const auto [it, added] = ids.try_emplace(typeName, 0);
    if (added) it->second = nextComponentId();
    return it->second;
}
}   // namespace detail

namespace {
// Freed indices wait in line until this many are free, so a destroyed entity's slot
// isn't handed straight to the next new one: entity order stays creation order, and
// stale handles fail the generation check for longer.
constexpr size_t kMinFreeBeforeReuse = 1024;
}   // namespace

uint64_t World::newLifetime() {
    static std::atomic<uint64_t> next{1};
    return next.fetch_add(1, std::memory_order_relaxed);
}

World& World::operator=(const World& other) {
    if (this == &other) return *this;
    m_lifetime = newLifetime();   // a copy is another world, even with the same entities
    m_levelEpoch = other.m_levelEpoch;
    m_generations = other.m_generations;
    m_alive = other.m_alive;
    m_free = other.m_free;
    m_count = other.m_count;
    m_sceneLayers = other.m_sceneLayers;
    m_pools.clear();
    m_pools.resize(other.m_pools.size());
    for (size_t i = 0; i < other.m_pools.size(); ++i) {
        if (other.m_pools[i]) m_pools[i] = other.m_pools[i]->clone();
    }
    return *this;
}

size_t World::bytes() const {
    size_t total = m_generations.capacity() * sizeof(uint32_t) + m_alive.capacity() * sizeof(uint8_t) +
                   m_free.size() * sizeof(uint32_t) + m_pools.capacity() * sizeof(m_pools[0]);
    for (const auto& pool : m_pools) {
        if (pool) total += pool->bytes();
    }
    return total;
}

Entity World::create() {
    uint32_t index;
    if (m_free.size() > kMinFreeBeforeReuse) {
        index = m_free.front();
        m_free.pop_front();
    } else {
        index = static_cast<uint32_t>(m_generations.size());
        m_generations.push_back(0);
        m_alive.push_back(0);
    }
    m_alive[index] = 1;
    ++m_count;
    return Entity{index, m_generations[index]};
}

World World::withoutComponents() const {
    World result;
    result.m_generations = m_generations;
    result.m_alive = m_alive;
    result.m_free = m_free;
    result.m_count = m_count;
    return result;
}

World World::withEntities(std::span<const Entity> live) {
    World result;
    for (const Entity e : live) {
        if (!e.valid()) continue;
        if (e.index >= result.m_generations.size()) {
            // Slots in between stay free, one generation on, as if they'd been destroyed.
            result.m_generations.resize(size_t(e.index) + 1, 1);
            result.m_alive.resize(size_t(e.index) + 1, 0);
        }
        if (result.m_alive[e.index]) continue;   // listed twice
        result.m_generations[e.index] = e.generation;
        result.m_alive[e.index] = 1;
        ++result.m_count;
    }
    for (uint32_t i = 0; i < result.m_generations.size(); ++i) {
        if (!result.m_alive[i]) result.m_free.push_back(i);
    }
    return result;
}

void World::destroy(Entity e) {
    if (!alive(e)) return;
    for (auto& pool : m_pools) {
        if (pool) pool->remove(e.index);
    }
    m_alive[e.index] = 0;
    ++m_generations[e.index];
    m_free.push_back(e.index);
    --m_count;
}

Entity World::clone(Entity e) {
    if (!alive(e)) return kNullEntity;
    const Entity copy = create();
    for (auto& pool : m_pools) {
        if (pool) pool->copy(e.index, copy);
    }
    return copy;
}

void World::clear() {
    m_generations.clear();
    m_alive.clear();
    m_free.clear();
    m_count = 0;
    m_pools.clear();
    m_sceneLayers.clear();
}

Entity World::entityAt(size_t n) const {
    for (uint32_t i = 0; i < m_generations.size(); ++i) {
        if (m_alive[i] && n-- == 0) return Entity{i, m_generations[i]};
    }
    return kNullEntity;
}

}   // namespace shockwave
