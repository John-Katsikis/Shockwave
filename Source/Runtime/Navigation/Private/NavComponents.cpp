#include <Navigation/NavComponents.h>

#include <Engine/Components.h>
#include <Navigation/NavMesh.h>

#include <Assets/AssetGraph.h>

namespace shockwave {

void registerNavigationComponents() {
    // A scene's baked navigation mesh sits beside it; without one Play bakes it.
    registerAssetProvider("navigation", {".swscene"}, [](AssetReader& r, std::string&) {
        r.path(navMeshPathFor(r.file()), "navigation mesh", 0, AssetKind::NavMesh, false);
        return true;
    });
    registerComponent<NavMeshSettings>(
        "NavMeshSettings",
        {
            enumField("geometry", &NavMeshSettings::geometry, {"Static colliders", "Render meshes", "Both"}),
            field("agent_radius", &NavMeshSettings::agentRadius, 0.01f, 0.05f, 10.0f),
            field("agent_height", &NavMeshSettings::agentHeight, 0.01f, 0.1f, 20.0f),
            field("max_climb", &NavMeshSettings::maxClimb, 0.01f, 0.0f, 10.0f),
            field("max_slope", &NavMeshSettings::maxSlope, 0.5f, 0.0f, 89.0f),
            field("cell_size", &NavMeshSettings::cellSize, 0.005f, 0.02f, 2.0f),
            field("cell_height", &NavMeshSettings::cellHeight, 0.005f, 0.02f, 2.0f),
            field("tile_size", &NavMeshSettings::tileSize, 1.0f, 16.0f, 256.0f),
            field("auto_bounds", &NavMeshSettings::autoBounds),
            field("bounds_min", &NavMeshSettings::boundsMin, 0.1f),
            field("bounds_max", &NavMeshSettings::boundsMax, 0.1f),
            field("max_agents", &NavMeshSettings::maxAgents, 1.0f, 1.0f, 4096.0f),
        },
        "Navigation");
    registerComponent<NavAgent>(
        "NavAgent",
        {
            field("speed", &NavAgent::speed, 0.05f, 0.0f, 100.0f),
            field("acceleration", &NavAgent::acceleration, 0.1f, 0.0f, 1000.0f),
            field("radius", &NavAgent::radius, 0.01f, 0.05f, 10.0f),
            field("height", &NavAgent::height, 0.01f, 0.1f, 20.0f),
            field("stopping_distance", &NavAgent::stoppingDistance, 0.01f, 0.0f, 100.0f),
            field("target", &NavAgent::target),
            field("destination", &NavAgent::destination, 0.05f),
            field("has_destination", &NavAgent::hasDestination),
            enumField("avoidance", &NavAgent::avoidance, {"None", "Low", "Medium", "High"}),
            field("separation", &NavAgent::separation, 0.01f, 0.0f, 20.0f),
            field("face_movement", &NavAgent::faceMovement),
            field("enabled", &NavAgent::enabled),
        },
        "Navigation");
    registerComponent<NavLink>(
        "NavLink",
        {
            field("end", &NavLink::end),
            field("bidirectional", &NavLink::bidirectional),
            field("cost", &NavLink::cost, 0.05f, 0.0f, 1000.0f),
            field("kind", &NavLink::kind, 1.0f, 0.0f, 1000.0f),
            field("enabled", &NavLink::enabled),
        },
        "Navigation");
    registerComponent<NavModifier>(
        "NavModifier", {enumField("mode", &NavModifier::mode, {"Walkable", "Not walkable", "Ignore"})}, "Navigation");
}

std::vector<std::string> navLinkProblems(const World& world) {
    std::vector<std::string> out;
    world.forEachEntity([&](Entity e) {
        const NavLink* link = world.get<NavLink>(e);
        if (!link) return;
        const Name* name = world.get<Name>(e);
        const std::string who = "entity '" + (name ? name->value : std::to_string(e.index)) + "': ";
        if (!world.has<Transform>(e)) out.push_back(who + "NavLink needs a Transform: it is where the link starts");
        if (!link->end.valid() || !world.alive(link->end))
            out.push_back(who + "NavLink has no end: set end to the entity where the link lands");
        else if (link->end == e)
            out.push_back(who + "NavLink ends where it starts: set end to another entity");
        else if (!world.has<Transform>(link->end))
            out.push_back(who + "NavLink's end has no Transform, so there is nowhere to land");
        if (!(link->cost > 0.0f)) out.push_back(who + "NavLink cost must be positive");
    });
    return out;
}

}   // namespace shockwave
