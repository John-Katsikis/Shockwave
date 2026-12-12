// .swragdoll files (AN5): parsing, caching and checks. The ragdoll's behaviour is in
// AnimationWorld.cpp. See Ragdoll.h.
#include <Animation/Ragdoll.h>

#include <Animation/Animation.h>
#include <Animation/AnimationGraph.h>

#include <Assets/Assets.h>
#include <Engine/Components.h>

#include <chrono>
#include <cmath>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>

namespace shockwave {
namespace {

bool fail(Diagnostic& error, const std::string& shown, int line, const std::string& message) {
    error = Diagnostic{};
    error.code = "RagdollInvalid";
    error.file = shown;
    error.line = line;
    error.message = message;
    return false;
}

bool positive(float v) { return std::isfinite(v) && v > 0; }

}   // namespace

bool parseRagdoll(const std::string& text, const std::string& shown, RagdollData& out, Diagnostic& error) {
    out = RagdollData{};
    std::istringstream lines(text);
    std::string raw;
    int number = 0;
    bool header = false;
    while (std::getline(lines, raw)) {
        ++number;
        if (const auto hash = raw.find('#'); hash != std::string::npos) raw.resize(hash);
        std::istringstream row(raw);
        std::string key;
        if (!(row >> key)) continue;
        if (!header) {
            int version = 0;
            if (key != "swragdoll" || !(row >> version) || version != 1)
                return fail(error, shown, number, "the first line must be: swragdoll 1");
            header = true;
            continue;
        }
        if (key == "model") {
            std::string extra;
            if (!out.model.empty()) return fail(error, shown, number, "model is given twice");
            if (!(row >> out.model) || (row >> extra))
                return fail(error, shown, number, "expected: model <path of the model> (one word, no spaces)");
            continue;
        }
        if (key != "body") return fail(error, shown, number, "unknown line \"" + key + "\"; expected model or body");
        RagdollBodyData body;
        body.line = number;
        std::string shape;
        if (!(row >> body.joint >> shape)) return fail(error, shown, number, "body needs a joint and a shape");
        for (const RagdollBodyData& other : out.bodies)
            if (other.joint == body.joint)
                return fail(error, shown, number, "joint \"" + body.joint + "\" already has a body");
        if (shape == "capsule") {
            body.shape = Collider::Shape::Capsule;
            if (!(row >> body.radius >> body.halfHeight) || !positive(body.radius) || !positive(body.halfHeight))
                return fail(error, shown, number, "capsule needs a radius and a half height, both above 0");
        } else if (shape == "sphere") {
            body.shape = Collider::Shape::Sphere;
            if (!(row >> body.radius) || !positive(body.radius))
                return fail(error, shown, number, "sphere needs a radius above 0");
        } else if (shape == "box") {
            body.shape = Collider::Shape::Box;
            if (!(row >> body.halfExtents.x >> body.halfExtents.y >> body.halfExtents.z) ||
                !positive(body.halfExtents.x) || !positive(body.halfExtents.y) || !positive(body.halfExtents.z))
                return fail(error, shown, number, "box needs three half extents, all above 0");
        } else {
            return fail(error, shown, number, "unknown shape \"" + shape + "\"; expected capsule, sphere or box");
        }
        bool swingSet = false, twistSet = false;
        std::string word;
        while (row >> word) {
            if (word == "mass") {
                if (!(row >> body.mass) || !positive(body.mass))
                    return fail(error, shown, number, "mass needs a number of kg above 0");
            } else if (word == "parent") {
                std::string parent;
                if (body.parent >= 0) return fail(error, shown, number, "parent is given twice");
                if (!(row >> parent)) return fail(error, shown, number, "parent needs a joint");
                for (size_t i = 0; i < out.bodies.size(); ++i)
                    if (out.bodies[i].joint == parent) body.parent = int(i);
                if (body.parent < 0)
                    return fail(error, shown, number, "parent \"" + parent + "\" has no body on an earlier line");
            } else if (word == "swing" || word == "twist") {
                float& value = word == "swing" ? body.swing : body.twist;
                if (!(row >> value) || !std::isfinite(value) || value < 0 || value > 180)
                    return fail(error, shown, number, word + " needs degrees from 0 to 180");
                (word == "swing" ? swingSet : twistSet) = true;
            } else if (word == "hinge") {
                if (!(row >> body.hingeMin >> body.hingeMax) || !std::isfinite(body.hingeMin) ||
                    !std::isfinite(body.hingeMax) || body.hingeMin > body.hingeMax || body.hingeMin < -180 ||
                    body.hingeMax > 180)
                    return fail(error, shown, number, "hinge needs a minimum and a maximum in degrees, -180 to 180");
                body.kind = RagdollBodyData::Joint::Hinge;
            } else {
                return fail(error, shown, number, "unknown word \"" + word + "\" on a body line");
            }
        }
        if (body.kind == RagdollBodyData::Joint::Hinge && (swingSet || twistSet))
            return fail(error, shown, number, "a body hangs by a hinge or by swing and twist, not both");
        if (body.parent < 0 && (swingSet || twistSet || body.kind == RagdollBodyData::Joint::Hinge))
            return fail(error, shown, number, "swing, twist and hinge need a parent");
        if (body.parent >= 0 && body.kind == RagdollBodyData::Joint::None)
            body.kind = RagdollBodyData::Joint::SwingTwist;
        out.bodies.push_back(body);
    }
    if (!header) return fail(error, shown, 1, "the first line must be: swragdoll 1");
    if (out.bodies.empty()) return fail(error, shown, number, "a ragdoll needs at least one body line");
    return true;
}

std::shared_ptr<const RagdollData> loadRagdoll(const std::filesystem::path& path, std::string* error) {
    struct Entry {
        std::shared_ptr<const RagdollData> data;
        std::string error;
        std::filesystem::file_time_type written{};
        std::chrono::steady_clock::time_point checked{};
    };
    static std::mutex mutex;
    static std::map<std::filesystem::path, Entry> cache;
    std::lock_guard lock(mutex);
    const auto now = std::chrono::steady_clock::now();
    auto found = cache.find(path);
    if (found != cache.end() && now - found->second.checked < std::chrono::milliseconds(500)) {
        if (error) *error = found->second.error;
        return found->second.data;
    }
    std::error_code ec;
    const auto written = std::filesystem::last_write_time(path, ec);
    Entry& entry = cache[path];
    entry.checked = now;
    if (found != cache.end() && !ec && written == entry.written && (entry.data || !entry.error.empty())) {
        if (error) *error = entry.error;
        return entry.data;
    }
    entry.written = ec ? std::filesystem::file_time_type{} : written;
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        entry.data = nullptr;
        entry.error = "can't open " + path.filename().string();
    } else {
        std::ostringstream text;
        text << file.rdbuf();
        auto data = std::make_shared<RagdollData>();
        Diagnostic problem;
        if (parseRagdoll(text.str(), path.filename().string(), *data, problem)) {
            entry.data = std::move(data);
            entry.error.clear();
        } else {
            entry.data = nullptr;
            entry.error = problem.text();
        }
    }
    if (error) *error = entry.error;
    return entry.data;
}

std::vector<std::string> validateRagdoll(const RagdollData& ragdoll, const ModelData& model) {
    std::vector<std::string> problems;
    for (const RagdollBodyData& body : ragdoll.bodies) {
        bool found = false;
        for (const ModelNode& node : model.nodes) found |= node.name == body.joint;
        if (!found)
            problems.push_back(
                "line " + std::to_string(body.line) + ": joint \"" + body.joint + "\" isn't a node of the model");
    }
    return problems;
}

std::vector<AnimationProblem> validateRagdollComponent(const World& world, Entity e, const Assets& assets) {
    std::vector<AnimationProblem> problems;
    const Ragdoll* component = world.get<Ragdoll>(e);
    if (!component || !component->enabled) return problems;
    const ModelRenderer* renderer = world.get<ModelRenderer>(e);
    if (!renderer) {
        problems.push_back({"Ragdoll needs a ModelRenderer on the same entity: its bodies pose that model"});
        return problems;
    }
    const AnimationGraph* graph = world.get<AnimationGraph>(e);
    if (!world.has<Animator>(e) && !(graph && graph->enabled && !graph->graph.empty())) {
        problems.push_back(
            {"Ragdoll needs an Animator or an enabled AnimationGraph on the same entity: it takes over from "
             "the animation, and without one it never starts"});
        return problems;
    }
    if (component->ragdoll.empty()) {
        problems.push_back({"Ragdoll names no .swragdoll file"});
        return problems;
    }
    std::string error;
    const auto data = loadRagdoll(assets.contentRoot() / component->ragdoll, &error);
    if (!data) {
        problems.push_back({"Ragdoll " + component->ragdoll + ": " + error});
        return problems;
    }
    const auto asset = assets.model(renderer->model);
    if (!asset) return problems;
    if (!data->model.empty() && data->model != assets.modelName(renderer->model))
        problems.push_back(
            {"Ragdoll " + component->ragdoll + " was written for " + data->model + ", but the entity shows " +
                 assets.modelName(renderer->model),
             true});
    for (const std::string& problem : validateRagdoll(*data, asset->data))
        problems.push_back({"Ragdoll " + component->ragdoll + " " + problem});
    return problems;
}

}   // namespace shockwave
