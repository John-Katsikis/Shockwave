# AI: perception, memory, behaviour trees and tactical queries for agents during Play.
# Physics reaches it through a ray callback that PlaySession sets, so it depends only on
# Engine and Navigation. See docs/AI.md.
shockwave_module(AI PUBLIC_DEPS Shockwave::Engine PRIVATE_DEPS Shockwave::Navigation)
