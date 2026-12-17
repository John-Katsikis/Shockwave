#pragma once

// Bots as players (AI5, docs/AI.md#bots): a bot's intent (AIWorld::botIntent) as the same
// net::InputCommand a person's controller makes (InputSampler), so a game's rules can't
// tell them apart and one movement and weapon code path serves both. The host fills a
// player slot with a bot by feeding its pawn this command where a client's would go.
//
//     AIBotIntent intent;
//     if (game.ai().botIntent(bot, intent)) pawn.input = aiBotCommand(intent, incarnation, ammo == 0);
//
// It lives here, not in the AI module, so AI knows nothing of networking: a brain of your
// own sets AIBot.goal, AIAim and AIFire (or fills an AIBotIntent itself) and this turns it
// into a command.

#include <AI/AIWorld.h>
#include <Network/Messages.h>

#include <cstdint>

namespace shockwave {

// moveX and moveZ: the walk direction turned into the command's own facing (its yaw, as
// encoded) and scaled to -127..127; yaw and pitch encoded with net::encodeYaw and
// net::encodePitch, as InputSampler encodes a person's; fire held from intent.fire, sprint
// held from intent.sprint; reload pressed when `reload` (the game passes "ammo is 0").
// targetTick and the view fields stay 0: the host fills its own command's tick.
net::InputCommand aiBotCommand(const AIBotIntent& intent, uint32_t incarnation, bool reload = false);

// The same from the bot's intent this tick; a command that does nothing (aim kept at 0)
// when the entity isn't a bot.
net::InputCommand aiBotCommand(const AIWorld& ai, Entity bot, uint32_t incarnation, bool reload = false);

}   // namespace shockwave
