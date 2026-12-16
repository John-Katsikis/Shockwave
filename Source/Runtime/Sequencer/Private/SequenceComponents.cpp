// SequencePlayer and SequenceSpawned, and what a .swsequence names for the asset graph.
#include <Sequencer/SequenceWorld.h>

#include <Assets/AssetGraph.h>
#include <Engine/AssetReferences.h>
#include <Engine/Components.h>
#include <Projects/Diagnostic.h>

#include <iomanip>
#include <sstream>

namespace shockwave {

void registerSequencerComponents() {
    registerComponent<SequencePlayer>(
        "SequencePlayer",
        {field("sequence", &SequencePlayer::sequence), field("play_on_start", &SequencePlayer::playOnStart),
         field("loop", &SequencePlayer::loop), field("skippable", &SequencePlayer::skippable),
         field("lock_input", &SequencePlayer::lockInput), field("playing", &SequencePlayer::playing),
         field("tick", &SequencePlayer::tick, 1, 0, 3600 * 240)},
        "Sequencer");
    registerAssetPathField("SequencePlayer", "sequence", AssetKind::Other);
    registerComponent<SequenceSpawned>(
        "SequenceSpawned", {field("player", &SequenceSpawned::player), field("alias", &SequenceSpawned::alias)},
        "Sequencer");
    registerComponent<SequenceCameraRestore>(
        "SequenceCameraRestore",
        {field("player", &SequenceCameraRestore::player), field("primary", &SequenceCameraRestore::primary)},
        "Sequencer");
    registerComponent<SequenceBlend>(
        "SequenceBlend",
        {field("from_position", &SequenceBlend::fromPosition), field("from_rotation", &SequenceBlend::fromRotation),
         field("from_fov", &SequenceBlend::fromFov, 0.5f, 1.0f, 170.0f)},
        "Sequencer");
    // A sequence names prefabs it spawns, sounds it plays and asset-valued keys.
    registerAssetProvider("sequence", {".swsequence"}, [](AssetReader& r, std::string& error) {
        SequenceData data;
        Diagnostic problem;
        const bool ok = parseSequence(r.text(), r.id(), data, problem);
        if (!ok) error = problem.text();
        for (const SequenceBinding& b : data.bindings)
            if (b.kind == SequenceBinding::Kind::Spawn)
                r.content(b.target, "bind " + b.alias, b.line, AssetKind::Prefab);
        for (const SequenceAudio& a : data.audio) r.content(a.clip, "audio", a.line, AssetKind::Audio);
        for (const SequenceTrack& t : data.tracks) {
            const Field* f = trackField(t);
            if (!f) continue;
            for (const SequenceKey& k : t.keys) {
                std::istringstream in(k.value);
                std::string name;
                if (!(in >> std::quoted(name)) || name.empty() || name == "none") continue;
                const std::string via = "track " + t.alias + " " + t.component + "." + t.field;
                switch (f->type) {
                case FieldType::Mesh: r.named(name, AssetKind::Builtin, via, k.line); break;
                case FieldType::Texture:
                    if (name != "white") r.named(name, AssetKind::Texture, via, k.line);
                    break;
                case FieldType::Model: r.named(name, AssetKind::Model, via, k.line); break;
                case FieldType::Material:
                    if (name.find('.') == std::string::npos)
                        r.named(name, AssetKind::Builtin, via, k.line);
                    else
                        r.content(name, via, k.line, AssetKind::Material);
                    break;
                case FieldType::AudioClip: r.content(name, via, k.line, AssetKind::Audio); break;
                case FieldType::UIDocument: r.content(name, via, k.line, AssetKind::UIDocument); break;
                default: break;
                }
            }
        }
        return ok;
    });
}

}   // namespace shockwave
