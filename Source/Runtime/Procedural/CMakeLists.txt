# Procedural: .swpcg graphs that fill volumes with entities and instances, in the editor
# and (opt-in) at Play. See docs/Procedural.md.
shockwave_module(Procedural PUBLIC_DEPS Shockwave::Engine)
# The same seed gives the same level on every machine: no fused multiply-adds, which some
# compilers make on their own (Clang on ARM) and others don't.
if(NOT MSVC)
    target_compile_options(ShockwaveProcedural PRIVATE -ffp-contract=off)
endif()
