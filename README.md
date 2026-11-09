# DS-DAW 2

SoundFont channel rack + mixer, using the same GUI as `../project` (GLFW + RmlUi + nanovg, Skale look).
It is built with plain `make`, with no CMake.

## Build / run

    sudo apt install build-essential pkg-config libglfw3-dev libfreetype-dev libasound2-dev zenity
    make -j$(nproc)
    ./ds-daw2 [some.sf2]

`make clean` removes only the app objects. `make distclean` also removes the vendor libraries.

## What it does

* **Main SoundFont.** The default is `resources/soundfonts/FluidR3_GM.sf2`. You can change it with the
  folder button or by clicking the SoundFont name in the top bar (opens a zenity file dialog), with the
  *SoundFonts* browser tab, or by dropping a `.sf2` file on the window. The program remembers it between runs.
* **Instrument per channel.** There are 32 channels; channel 10 is drums (bank 128). You can set an
  instrument in several ways:
  - click a preset in the *Presets* browser tab (it goes to the selected channel)
  - use the *Instrument* drop-down in the channel rack
  - use the ▲▼ arrows on each rack row, or the ←/→ keys
* **Sampler channels.** Any channel can play a WAV file instead of a SoundFont preset. Load one
  from the *Samples* browser tab (`resources/samples`), or drop a `.wav` file on the window; it goes
  to the selected channel. The rack then shows the sampler settings:
  - **Root**: the key that plays the sample at its own pitch (default C4); other keys repitch it
  - **1-Shot**: on = play to the end (drums), off = stop on key release
  - **Rev** (reverse), **Att** / **Rel** (attack / release), **Start** / **End** (trim, Shift+wheel = fine)
  - ←/→ (or the ▲▼ arrows) step to the previous / next WAV in the same folder; **To SF2** drops the sample
  The sampler reads 8/16/24/32-bit PCM and 32/64-bit float WAVs, mono or stereo.
* **Play with MIDI notes.**
  - MIDI input uses the ALSA sequencer. It connects to every MIDI source by itself, including
    devices you plug in later.
  - `Follow` mode: all MIDI input plays the selected channel.
  - `Multi` mode: MIDI channel N plays rack channel N (so only channels 1-16 are reachable this way).
    Program change and bank select (CC0) work.
  - You can also play with the computer keyboard (`Z S X D C…` / `Q 2 W 3 E…`, PgUp/PgDn changes
    the octave) or by clicking the on-screen keyboard.
* **Mixer out per channel.** Each channel renders on its own TinySoundFont instance (they share
  the sample data) and goes through its own strip: fader, pan, mute, solo and a stereo post-fader
  meter. The strips feed the master bus, which goes to ALSA.

* **Playlist + piano roll (MIDI sequencer).**
  - A pattern is MIDI for one rack channel. Clips of patterns go on the playlist tracks; a pattern
    loops inside a longer clip.
  - The piano roll is polyphonic and has a velocity lane. Its toolbar has pattern clone and delete,
    a channel picker, snap (straight and triplet), pattern length in bars, and quantize.
  - **Pat** loops the current pattern. **Song** plays the playlist.
  - The sequencer runs in the audio thread. You can edit while it plays without cutting notes.
  - **Record** (Ctrl+R) writes what you play (MIDI keyboard, PC keys or on-screen keys) into the
    current pattern while the transport runs. Playback overdubs as it loops.

The session (SoundFont, programs, samples + sampler settings, mixer) is saved to `~/.config/ds-daw2/session.ini` and the song to
`~/.config/ds-daw2/song.txt`. The first run starts with a demo song.

## Keys

| Key | Action |
|---|---|
| Space | play / pause |
| Ctrl+R | record |
| F5 / F6 / F7 / F4 / F9 | playlist / channel rack / piano roll / keyboard / mixer |
| Del, Ctrl+A, Ctrl+Q | piano roll: delete, select all, quantize |
| Ctrl+↑/↓ (+Shift) | piano roll: transpose selection by a semitone (octave) |
| F8 | browser |
| ↑ / ↓ | select channel |
| Piano roll mouse | drag on empty = new note, drag a note = move (edge = resize), right click = delete, Ctrl+drag = box select, Ctrl+wheel = zoom, Alt+wheel = row height |
| ← / → | previous / next instrument |
| PgUp / PgDn | octave |
| Esc | panic |
| F12 | RmlUi debugger |
| Click the logo | menu: **New Song** (click twice: empties the song, resets rack + mixer, keeps the SoundFont) |

## Layout

    src/main.cpp            window, input, main loop
    src/Song.*              song model (patterns, clips, tracks) + song file
    src/AppState.*          UI state, session file, song -> sequence compiler
    src/audio/Engine.*      SoundFont engine, sequencer, per-channel mixer, ALSA output
    src/audio/Sampler.*     WAV loader + per-channel sampler voices
    src/audio/MidiIn.*      ALSA sequencer MIDI input
    src/ui/                 WindowManager, BrowserPanel, RackPanel, PlaylistView, PianoRollView,
                            KeyboardView, MixerView, NvgView
    assets/ui/              main.rml, skale.rcss
    vendor/                 RmlUi (Core+Debugger+GLFW/GL3 backends), nanovgx2, TinySoundFont, stb
