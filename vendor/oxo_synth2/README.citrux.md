# oxo_synth2 EngineCore (vendored)

The engine of Oxo Synth2 (https://github.com/chab/oxo_synth2, MIT, (c) 2026 Francois Chabloz,
(c) 2026 sl23): a clean-room recreation of the Synth1 freeware synthesizer, which also reads its
`.sy1` patches. Copied unmodified from commit c517c83af4109474250b13c83c4f32448fbe3a7e.
Citrux's One instrument (`src/audio/OneSynth.*`) wraps it; only that file includes these
headers (they need C++20; the Makefile builds it so). PatchLibrary.hpp (zip banks, zlib) is not used.
