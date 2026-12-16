// What a sequence does besides writing fields and firing events: camera cuts, sound,
// subtitles and the input lock. See SequenceWorld.h.
#include <Sequencer/SequenceWorld.h>

#include "SequenceRuntime.h"

namespace shockwave {

void SequenceWorld::onBegin(Entity, const SequencePlayer&, Instance&, bool) {}

void SequenceWorld::onEvaluate(Entity, Instance&, float, float) {}

void SequenceWorld::onEnd(Entity, Instance&) {}

}   // namespace shockwave
