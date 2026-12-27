#pragma once

// Texture streaming by distance (texture_streaming, docs/Optimisation.md): the arithmetic
// that decides how many of a material texture's largest levels a draw needs. The renderer
// keeps, for each texture, the finest level any draw asked for, and drops the levels
// above it from the GPU after they've gone unwanted for a while.

#include <Renderer/Mesh.h>

#include <glm/glm.hpp>

#include <cstdint>
#include <span>

namespace shockwave {

// Levels kept above what a surface facing the camera needs: grazing angles, anisotropic
// filtering and UVs denser than the mesh's average all ask for finer levels.
inline constexpr uint32_t kStreamingSafetyLevels = 1;
// Frames a texture must want fewer levels before they're dropped. More detail is brought
// back on the first frame that wants it.
inline constexpr uint32_t kStreamingDropFrames = 90;

// How many UV units a mesh's surface spans per metre: the square root of its total UV
// area over its total area. 0 for a mesh without UVs or without area.
float meshUvDensity(std::span<const Vertex> vertices, std::span<const uint32_t> indices);
// The mesh's bounding sphere: xyz its centre (the middle of its box), w its radius.
glm::vec4 meshBoundingSphere(std::span<const Vertex> vertices);

// What one draw needs, before the texture's size: log2 of texels on screen per pixel for a
// texture one texel wide. A texture of size S then needs level log2(S) + this. uvDensity
// is the mesh's (meshUvDensity) and uvScale the material's tiling; worldScale the draw's
// largest axis scale; pixelsPerMetre how big a metre looks at the nearest point of the draw.
// Bigger is coarser: the finest a texture's draws ask for is the smallest.
float streamingLodBias(float uvDensity, float uvScale, float worldScale, float pixelsPerMetre);
// Pixels a metre covers at distance metres, for a perspective camera whose vertical
// projection scale is projectionY (projection[1][1]) and image viewportHeight tall.
float perspectivePixelsPerMetre(float projectionY, float viewportHeight, float distance);
// The first level a texture of this size needs for that bias, with the safety levels kept:
// 0 (every level) up to levels - 1.
uint32_t streamingFirstMip(uint32_t width, uint32_t height, uint32_t levels, float lodBias);

}   // namespace shockwave
