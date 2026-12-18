#pragma once

// Surface types (DS1, docs/Surfaces.md): which row of the project's
// Config/Surfaces.swsurfaces a hit on an entity uses. The table and the impact it makes
// (decal, effect, sound) are GameFramework/Surfaces.h.

#include <Engine/World.h>

#include <string>

namespace shockwave {

class Assets;

// The surface of what a ray hit: the entity's PhysicsSurface (or the nearest ancestor's);
// else the surface of its MeshRenderer's material, or of the first material override of
// its ModelRenderer; else "default". assets may be null (then materials aren't read).
std::string surfaceAt(const World& world, const Assets* assets, Entity hit);

}   // namespace shockwave
