#include <GameFramework/AIController.h>

#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

namespace shockwave {

net::InputCommand aiBotCommand(const AIBotIntent& intent, uint32_t incarnation, bool reload) {
    net::InputCommand c;
    c.incarnation = incarnation;
    c.yaw = net::encodeYaw(intent.yaw);
    c.pitch = net::encodePitch(intent.pitch);
    glm::vec3 move(intent.move.x, 0, intent.move.z);
    const float length = glm::length(move);
    if (length > 1e-4f) {
        // Into the frame the host turns it back out of (commandMoveDirection): the
        // command's yaw as the host decodes it, so the walk is exact.
        const glm::vec3 local =
            glm::inverse(glm::quat(glm::vec3(0, net::decodeYaw(c.yaw), 0))) * (move / std::max(length, 1.0f));
        int x = int(std::lround(local.x * 127.0f)), z = int(std::lround(local.z * 127.0f));
        x = std::clamp(x, -127, 127);
        z = std::clamp(z, -127, 127);
        while (x * x + z * z > 128 * 128) {   // the rule a client's command must keep (InputCommand::invalid)
            x -= (x > 0) - (x < 0);
            z -= (z > 0) - (z < 0);
        }
        c.moveX = int8_t(x);
        c.moveZ = int8_t(z);
    }
    if (intent.fire) c.heldBits |= net::InputCommand::kHeldFire;
    if (intent.sprint && length > 1e-4f) c.heldBits |= net::InputCommand::kHeldSprint;
    if (reload) c.pressedBits |= net::InputCommand::kPressedReload;
    return c;
}

net::InputCommand aiBotCommand(const AIWorld& ai, Entity bot, uint32_t incarnation, bool reload) {
    AIBotIntent intent;
    if (!ai.botIntent(bot, intent)) {
        net::InputCommand c;
        c.incarnation = incarnation;
        return c;
    }
    return aiBotCommand(intent, incarnation, reload);
}

}   // namespace shockwave
