# DS-DAW use of Dexed

DS-DAW 2's *Dexed* instrument builds only Dexed's sound engine from this copy of
[Dexed](https://github.com/asb2m10/dexed) (Pascal Gauthier and contributors):

- `source/msfa/` — the msfa engine (Google, Pascal Gauthier, Jean Pierre Cimalando; Apache License 2.0):
  `dx7note`, `env`, `exp2`, `fm_core`, `fm_op_kernel`, `freqlut`, `lfo`, `pitchenv`, `sin`, `porta`
- `source/engine/` — the Mark I and OPL engines (GNU GPL 3)

The plugin, its JUCE UI, tuning files and MTS-ESP are not built. `src/audio/dexed_compat/` in
DS-DAW stands in for the headers of those parts that the engine names (the JUCE logger, the Surge
tuning library, the MTS-ESP client); `src/audio/DexedSynth.cpp` provides the standard tuning and the
voice handling (DS-DAW's own code, modelled on Dexed's processor).

The engine is built with `-fwrapv`: msfa's phase and level arithmetic wraps around on purpose.

Changes to the files here, each marked with a `DS-DAW` comment:

- `source/msfa/dx7note.cc`: `Dx7Note`'s feedback history (`fb_buf_`) is set to 0 in the constructor
  (it was never initialised: a voice's first note started its feedback from leftover memory).
- `source/engine/EngineOpl.cpp`: `oplSin` returns 0 for shifts of 32 or more (undefined behaviour;
  on x86 a nearly silent operator came back loud).
