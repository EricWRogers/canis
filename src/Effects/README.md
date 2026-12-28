# Programs of effects

A `.vfxgraph` file may hold a `program` beside its `emitters`: an effect made in Canis Assets, as its editor
simulates and draws it. `VfxProgram` plays it. Files without one use the emitters as before.

`core/parallel.hpp`, `core/spatial.hpp`, `core/graph/effect.hpp`, `core/graph/effect_archive.hpp`,
`core/graph/effect_simulation.inl`, `effect_view.hpp` and `effect_gl.hpp` are copies from Canis Assets. Change them
there and run its `scripts/engine-effects.sh`. `Names.hpp` gives them names of their own, so that both can live in
one process. The other files belong to the engine.
