#pragma once

// Local fog volumes in a world (the polish pass, docs/Fog.md#fog-volumes): turning FogVolume
// components into what the renderer draws (Renderer/PostProcess.h FogVolumeDesc).

#include <Engine/Components.h>
#include <Renderer/PostProcess.h>

#include <glm/mat4x4.hpp>

#include <optional>
#include <string>

namespace shockwave {

// What a FogVolume draws, with worldMatrix its entity's place in the world; nothing when
// it can't be drawn (fogVolumeProblem says why).
std::optional<FogVolumeDesc> fogVolumeDesc(const FogVolume& volume, const glm::mat4& worldMatrix);

// What's wrong with a FogVolume, for `player --check` and the editor; empty when nothing.
std::string fogVolumeProblem(const FogVolume& volume);

}   // namespace shockwave
