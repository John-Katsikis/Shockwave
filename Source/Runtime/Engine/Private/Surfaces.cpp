#include <Engine/Surfaces.h>

#include <Assets/Assets.h>
#include <Assets/Material.h>
#include <Engine/Components.h>
#include <Engine/PhysicsComponents.h>

namespace shockwave {

namespace {

std::string materialSurface(const Assets* assets, MaterialHandle handle) {
    if (!assets || !handle.valid()) return {};
    const auto material = assets->material(handle);
    return material ? material->desc.surface : std::string();
}

}   // namespace

std::string surfaceAt(const World& world, const Assets* assets, Entity hit) {
    if (!hit.valid() || !world.alive(hit)) return "default";
    // The component wins, on the entity or its nearest ancestor (a pawn's capsule's parts).
    Entity e = hit;
    for (int depth = 0; depth < 64 && e.valid() && world.alive(e); ++depth) {
        if (const auto* s = world.get<PhysicsSurface>(e); s && !s->surface.empty()) return s->surface;
        const Parent* parent = world.get<Parent>(e);
        e = parent ? parent->entity : kNullEntity;
    }
    if (const auto* mesh = world.get<MeshRenderer>(hit))
        if (std::string s = materialSurface(assets, mesh->material); !s.empty()) return s;
    if (const auto* model = world.get<ModelRenderer>(hit); model && !model->materials.empty())
        if (std::string s = materialSurface(assets, model->materials.front().material); !s.empty()) return s;
    return "default";
}

}   // namespace shockwave
