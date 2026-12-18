// Kill cam (RP3, docs/Replays.md#kill-cam). Host and client keep, in memory, what they
// showed over the last killCamSeconds: once a tick at most, each network object's shown
// pose and its encoded state, and when each game event arrived. A kill cam draws from that
// ring through present() for a few seconds, following the killer. Nothing loads and the
// live simulation goes on underneath: present() only writes PresentationTransforms (and
// hides objects that didn't exist then), so the frame after the end is simply live again.
#include <Multiplayer/NetworkWorld.h>

#include "NetworkWorldImpl.h"

#include <Engine/Components.h>
#include <Engine/Hierarchy.h>

#include <algorithm>
#include <cmath>

namespace shockwave::net {

void NetworkWorld::Impl::allocateKillCam() {
    const float seconds = std::min(w.m_start.killCamSeconds, NetworkStart::kMaxKillCamSeconds);
    killCam.reset();
    stats.killCamRingBytes = 0;
    if (!(seconds > 0) || (w.m_role != NetworkRole::Authority && w.m_role != NetworkRole::Client)) return;
    killCam = std::make_unique<KillCam>();
    killCam->seconds = seconds;
    // One frame a tick, and two spare so the oldest frame a kill cam needs is still there.
    const uint32_t rate = std::max<uint32_t>(1, settings().tickRate);
    killCam->frames.resize(size_t(std::ceil(seconds * float(rate))) + 2);
    // Typical sizes up front, so a match doesn't allocate frame by frame: 32 objects of
    // 32 state bytes (a frame grows past that once, the first time it needs to). About
    // 1 MB for 6 s at 60 Hz.
    constexpr size_t kObjects = 32, kStateBytes = 32;
    for (KillCamFrame& f : killCam->frames) {
        f.poses.reserve(kObjects);
        f.states.reserve(kObjects * kStateBytes);
    }
    stats.killCamRingBytes =
        sizeof(KillCam) +
        killCam->frames.size() * (sizeof(KillCamFrame) + kObjects * (sizeof(KillCamPose) + kStateBytes));
}

const NetworkWorld::Impl::KillCamFrame* NetworkWorld::Impl::KillCam::frame(double at) const {
    const KillCamFrame* best = nullptr;
    for (uint32_t i = 0; i < count; ++i) {
        const KillCamFrame& f = frames[(next + frames.size() - count + i) % frames.size()];
        if (f.at > at) break;
        best = &f;
    }
    return best;
}

const NetworkWorld::Impl::KillCamFrame* NetworkWorld::Impl::KillCam::after(const KillCamFrame* f) const {
    if (!f) return nullptr;
    const size_t index = size_t(f - frames.data());
    const size_t newest = (next + frames.size() - 1) % frames.size();
    return index == newest ? nullptr : &frames[(index + 1) % frames.size()];
}

void NetworkWorld::Impl::recordKillCam() {
    if (!killCam || !w.m_world) return;
    KillCam& k = *killCam;
    const double interval = 1.0 / std::max<uint32_t>(1, settings().tickRate);
    if (k.count > 0) {
        const KillCamFrame& newest = k.frames[(k.next + k.frames.size() - 1) % k.frames.size()];
        if (now - newest.at < interval * 0.999) return;
    }
    // A kill cam reads frames from its start onwards: never overwrite the one it shows.
    KillCamFrame& f = k.frames[k.next];
    f.at = now;
    f.poses.clear();
    f.states.clear();
    const World& world = *w.m_world;
    const bool client = w.m_role == NetworkRole::Client;
    for (const NetObject& o : objects) {
        if (!world.alive(o.entity)) continue;
        const Transform* t = world.get<Transform>(o.entity);
        if (!t) continue;
        KillCamPose pose;
        pose.id = o.id;
        const PresentationTransform* p = client ? world.get<PresentationTransform>(o.entity) : nullptr;
        pose.shown = p ? p->value : *t;
        pose.stateAt = uint32_t(f.states.size());
        pose.stateBytes = o.stateBytes;
        f.states.insert(f.states.end(), o.state.begin(), o.state.begin() + o.stateBytes);
        f.poses.push_back(pose);
    }
    std::sort(f.poses.begin(), f.poses.end(), [](const KillCamPose& a, const KillCamPose& b) { return a.id < b.id; });
    k.next = uint32_t((k.next + 1) % k.frames.size());
    k.count = std::min<uint32_t>(k.count + 1, uint32_t(k.frames.size()));
}

namespace {

const NetworkWorld::Impl::KillCamPose* findPose(const NetworkWorld::Impl::KillCamFrame* f, uint64_t id) {
    if (!f) return nullptr;
    const auto it = std::lower_bound(
        f->poses.begin(), f->poses.end(), id,
        [](const NetworkWorld::Impl::KillCamPose& p, uint64_t v) { return p.id < v; });
    return it != f->poses.end() && it->id == id ? &*it : nullptr;
}

void setVisible(World& world, Entity e, bool mesh, bool model) {
    if (auto* m = world.get<MeshRenderer>(e)) m->visible = mesh;
    if (auto* m = world.get<ModelRenderer>(e)) m->visible = model;
}

}   // namespace

void NetworkWorld::Impl::showKillCam() {
    KillCam& k = *killCam;
    World& world = *w.m_world;
    k.shownAt = std::min(k.from + (now - k.began), k.until);
    const KillCamFrame* a = k.frame(k.shownAt);
    const KillCamFrame* b = k.after(a);
    if (!a || now - k.began >= k.until - k.from) {
        endKillCam();
        return;
    }
    const float t = b && b->at > a->at ? float(std::clamp((k.shownAt - a->at) / (b->at - a->at), 0.0, 1.0)) : 0.0f;
    for (const NetObject& o : objects) {
        if (!world.alive(o.entity)) continue;
        const KillCamPose* then = findPose(a, o.id);
        if (!then) {
            // It didn't exist then: hidden, with everything under it, until the end.
            if (std::find(k.hiddenRoots.begin(), k.hiddenRoots.end(), o.entity) != k.hiddenRoots.end()) continue;
            k.hiddenRoots.push_back(o.entity);
            for (const Entity e : subtree(world, o.entity)) {
                const auto* mesh = world.get<MeshRenderer>(e);
                const auto* model = world.get<ModelRenderer>(e);
                if (!mesh && !model) continue;
                k.hidden.push_back({e, mesh && mesh->visible, model && model->visible});
                setVisible(world, e, false, false);
            }
            continue;
        }
        const KillCamPose* next = findPose(b, o.id);
        const Transform shown = next ? Transform::blend(then->shown, next->shown, t) : then->shown;
        if (w.m_role == NetworkRole::Authority && !world.has<PresentationTransform>(o.entity))
            k.presented.push_back(o.entity);
        world.add<PresentationTransform>(o.entity, {shown});
    }
}

void NetworkWorld::Impl::endKillCam() {
    if (!killCam || !killCam->active) return;
    KillCam& k = *killCam;
    k.active = false;
    k.target = 0;
    if (World* world = w.m_world) {
        for (const KillCam::Hidden& h : k.hidden)
            if (world->alive(h.entity) && (world->has<MeshRenderer>(h.entity) || world->has<ModelRenderer>(h.entity)))
                setVisible(*world, h.entity, h.mesh, h.model);
        // The host draws Transforms: what the kill cam put over them goes.
        for (const Entity e : k.presented)
            if (world->alive(e) && world->has<PresentationTransform>(e)) world->remove<PresentationTransform>(e);
    }
    k.hidden.clear();
    k.hiddenRoots.clear();
    k.presented.clear();
}

bool NetworkWorld::startKillCam(uint64_t killerNetworkId, float seconds) {
    Impl& impl = *m_impl;
    if (!impl.killCam || !m_world || impl.killCam->count == 0 || !(seconds > 0)) return false;
    const Entity killer = entity(killerNetworkId);
    if (!killer.valid() || !m_world->alive(killer)) return false;
    Impl::KillCam& k = *impl.killCam;
    impl.endKillCam();
    const double oldest = k.frames[(k.next + k.frames.size() - k.count) % k.frames.size()].at;
    seconds = std::min(seconds, k.seconds);
    k.active = true;
    k.target = killerNetworkId;
    k.until = impl.now;
    k.from = std::max(impl.now - double(seconds), oldest);
    k.began = impl.now;
    k.shownAt = k.from;
    // The window's events, from the oldest still kept.
    const uint64_t kept = std::min<uint64_t>(impl.gameEventCount, kGameEventHistory);
    k.eventCursor = impl.gameEventCount - kept;
    while (k.eventCursor < impl.gameEventCount && k.eventAt[k.eventCursor % kGameEventHistory] < k.from)
        ++k.eventCursor;
    ++impl.stats.killCamsShown;
    return true;
}

void NetworkWorld::stopKillCam() { m_impl->endKillCam(); }

bool NetworkWorld::killCamActive() const { return m_impl->killCam && m_impl->killCam->active; }

uint64_t NetworkWorld::killCamTarget() const { return killCamActive() ? m_impl->killCam->target : 0; }

float NetworkWorld::killCamTime() const {
    return killCamActive() ? float(m_impl->killCam->shownAt - m_impl->killCam->until) : 0.0f;
}

bool NetworkWorld::killCamState(uint64_t networkId, ProfileValue& out) const {
    const Impl& impl = *m_impl;
    if (!killCamActive()) return false;
    const Impl::KillCamPose* pose = findPose(impl.killCam->frame(impl.killCam->shownAt), networkId);
    const auto found = impl.byId.find(networkId);
    if (!pose || found == impl.byId.end() || pose->stateBytes == 0) return false;
    const NetObject& o = impl.objects[found->second];
    if (!o.profile) return false;
    const Impl::KillCamFrame* f = impl.killCam->frame(impl.killCam->shownAt);
    return bool(decodeProfile(*o.profile, std::span(f->states).subspan(pose->stateAt, pose->stateBytes), out));
}

bool NetworkWorld::readKillCamEvent(ReceivedGameEvent& out) {
    Impl& impl = *m_impl;
    if (!killCamActive()) return false;
    Impl::KillCam& k = *impl.killCam;
    if (impl.gameEventCount - k.eventCursor > kGameEventHistory)
        k.eventCursor = impl.gameEventCount - kGameEventHistory;
    if (k.eventCursor >= impl.gameEventCount) return false;
    const double at = k.eventAt[k.eventCursor % kGameEventHistory];
    if (at > k.shownAt || at > k.until) return false;
    out = impl.gameEvents[k.eventCursor % kGameEventHistory];
    ++k.eventCursor;
    return true;
}

}   // namespace shockwave::net
