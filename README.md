# Citrux

[![Citrux video](https://img.youtube.com/vi/UceBGytYe0U/hqdefault.jpg)](https://www.youtube.com/watch?v=UceBGytYe0U)

[![Citrux video](https://img.youtube.com/vi/UexllPHFEkI/hqdefault.jpg)](https://www.youtube.com/watch?v=UexllPHFEkI)

Citrux is an electronic music workstation for IDM, ambient and effects-heavy electronic music.
It is a pattern-and-playlist DAW for Linux: a 32-channel rack, piano roll, playlist, mixer with
send buses, automation and audio clips, drawn with GLFW + RmlUi + nanovg.

Citrux is **Linux only** and optimized for it. Its workflow is inspired by the earlier versions of
FL Studio (the channel rack, patterns and playlist). It is an independent project, not affiliated
with or endorsed by Image-Line.

**Work in progress.** For now Citrux uses only ALSA, for both audio and MIDI (no JACK, PulseAudio
or PipeWire support yet).

* **Instruments**: SoundFont (one `.sf2` per channel), Sampler, Drum Sampler, Slicer, Drum Synth,
  HexWave, Effect (a wavetable synth), Wavetable 2, FM (Dexed, and an exact DX7), Mono, Acid, Oldtimer, Strings, Guitar, Pad, One (plays Synth1 `.sy1` patches), Squee (80s wavetable, plays ESQ-1 / SQ-80 `.syx` programs), Chip, Granular,
  Additive, Spectral (paint the sound), Noise and a singing voice (MBROLA).
* **68 effects**: audio effects (dynamics, filters, delays, reverbs, convolution, distortion,
  spectral and guitar pedals), modulators, and note effects that sit before the instrument
  (Arpeggiator, Chord, Pattern, Tracker, Note Circle, Drum Circle, Route, Note Delay, Recorder ...).
* Songs, effect and instrument presets, WAV export, MIDI input, English and Croatian interface,
  and a remote-control socket with an MCP server (`tools/ds-daw-mcp.py`) so an AI assistant can
  build songs.

It is built with plain `make`.

## Build / run

Debian / Ubuntu:

    sudo apt install build-essential pkg-config libglfw3-dev libfreetype-dev libasound2-dev zenity

Fedora:

    sudo dnf install gcc-c++ make pkgconf-pkg-config glfw-devel freetype-devel alsa-lib-devel zenity

Arch:

    sudo pacman -S --needed base-devel pkgconf glfw freetype2 alsa-lib zenity

Then:

    make -j$(nproc)
    ./citrux [some.sf2]

`make release` builds `./citrux-release`: optimized, without debug info and stripped (about 6 MB
instead of about 120), from its own `build-release/` folder.
`make clean` removes only the app objects. `make distclean` also removes the vendor libraries.

## Install

Just for you (no root needed):

    make install

This builds the release and puts the program, `assets/` and `resources/` in
`~/.local/share/citrux`, a `citrux` command in `~/.local/bin` and **Citrux** in your applications
menu (if it does not show up at once, log out and in again).

For every user on the computer: build as yourself first, then install with sudo (it goes to
`/usr/local`):

    make release
    sudo make install

(Building with sudo leaves root-owned files in the project, and a later `make` as yourself fails;
`sudo chown -R $USER: build-release citrux-release` fixes that.)

After changing the code, run the same install again to update the installed copy.

Uninstall the same way: `make uninstall` (or `sudo make uninstall`). Your own files are kept:
songs, presets and recordings in `~/Documents/citrux-files`, settings in `~/.config/ds-daw2`.

## What it does

* **SoundFonts per channel.** Every SoundFont channel has its own `.sf2` file, chosen in the
  Instrument window (the files in `resources/soundfonts`, or *Choose…*), or by dropping a `.sf2`
  file on the window (it goes to the selected channel). A new SoundFont channel starts with
  `resources/soundfonts/TimGM6mb.sf2`, a small (6 MB) General MIDI set (a file given on the
  command line replaces that default). Any other `.sf2` works too, e.g. your distribution's
  FluidR3_GM (`fluid-soundfont-gm`): a song whose SoundFont is not where it was saved finds a file of
  the same name in `/usr/share/sounds/sf2` or `/usr/share/soundfonts`.
  Channels using the same file share its sample data.
* **Channels.** The Channel Rack and the Mixer show only the channels in use; a new song starts
  empty. **Add instrument…** in the rack adds a channel in the next free
  slot (up to 32) with a **SoundFont** preset or an empty **Sample** channel, and opens the
  Instrument window (pick the WAV there with *Choose…*, or drag one from the browser's Samples tab onto the channel or the Instrument window). The
  × on a rack row removes the channel together with its patterns (asks first).
  Slot numbers stay fixed (CH 01, 02, 10…), so MIDI channels and saved songs keep matching.
  Right-click a channel's row for **Replace instrument**: pick SoundFont, Sample, HexWave,
  Effect, FM, Mono or Slicer; after a confirmation the channel gets that instrument (fresh
  settings) and keeps its patterns, mixer settings and effects.
  Channel 10 is the usual home of GM drums (bank 128). Songs saved before this list existed get
  their channels from their patterns, samples and effects.
* **HexWave synth.** *Add instrument… → HexWave* adds a polyphonic synth built on
  [stb_hexwave](vendor/stb_hexwave.h) (bandlimited oscillators made of six line segments):
  - **Header**: **Patch** (the preset's name, saved with the song; **<** / **>** step through its
    bank, **Load preset...**, **Save preset...**, **Random**) and **Bank** (`presets/instrument/hexwave` and every
    folder in it, a folder being a bank; then its presets: choosing one loads it).
  - Wave presets Saw, Square, Triangle, Alt saw, Stairs, or a custom shape (Reflect, Peak time,
    Half height, Zero wait; editing them switches the preset to Custom); the Instrument window
    draws one cycle as it sounds
  - oscillator B (its own wave or the same as A, level, octave -2..+2, detune; the picture shows
    B's own wave dimmer behind A), amp ADSR, volume; 16 voices, velocity, pitch bend +-2 semitones
  - **Sub / noise**: a sub oscillator (square or sine, -1 or -2 octaves) and white noise with its own
    decay (the longest: no decay); both go through the filter
  - **Porta**: Poly off = one voice, the last held key sounds; Legato: overlapping notes slide
    without a new attack (off: every note attacks and slides); Porta time: the slide
  - **Unison**: up to 7 detuned copies of A + B per note (random start phases, Unison detune = the
    total spread in cents); **Width** spreads them across the stereo field (unison off: A left, B right)
  - **Filter**: low pass 12 / 24 dB, high pass, band pass, notch, or Acid's three (**Ladder**,
    **Diode**, **Circuit**: per voice, the resonance peak at the cutoff; heavier on the CPU); cutoff,
    resonance, key track, velocity to cutoff (soft notes darker), and its own ADSR (Filter env -100..100 %)
  - **Shape mod**: the wave's shape moves while a note plays (HexWave morphs without clicks or
    aliasing). A decay envelope (Shape env -100..100 %, Shape decay) and the LFO push Peak time,
    Half height, Zero wait, or Peak+half (square toward triangle), on A, B or both
  - **LFO** per voice (restarts with each note): sine, triangle, saw, square or random; rate,
    delay (fades in, e.g. a late vibrato); to the shape, pitch (cents), cutoff and volume (tremolo)
* **Empty.** *Add instrument… → Empty (no instrument)*: a channel without an instrument. Its
  effects, fader, pan, sends, mute and solo still work, so it is the place to route Audio Clips into
  (Audio clips window → Mixer): e.g. all the vocal clips through one EQ and reverb with one fader.
* **Chip.** *Add instrument… → Chip (4-bit sound chips)*: the sound of 1980s game / computer sound
  chips (our own emulation of their behaviour). **Chip** sets the hardware's details: 2A03 (NES-style),
  DMG (Game Boy-style), SN76489, AY-3-8910: the volume curve (linear 4-bit or logarithmic steps), the
  noise shift register, the clock (Tuning *Chip clock*: notes as the chip's dividers make them,
  slightly off up high) and the console's output filter. **Channel**: Pulse (Duty 12.5 / 25 / 50 /
  75 %), Triangle (32 steps of 4 bits), Wave (a 32 x 4-bit table: saw, sine, square, organ, bass,
  soft triangle, narrow pulse, vocal), Noise (long: hiss, short: metallic; the chip's 16 rates,
  fixed or by key), Buzzer (the AY's hardware envelope at the note's pitch). Everything moves in
  **frames** (60 Hz, or 50 Hz PAL), as on the consoles: the 4-bit volume envelope (Volume 0-15,
  Attack, Decay = frames per step down, Sustain, Release), the **Arpeggio** (a chord cycled every
  Arp speed frames: one key plays a chord), the pitch **Sweep** (lasers, kicks, toms), **Vibrato**
  (with a delay), the **Duty sweep**. **Poly** (each note its own channel) or off (one channel, the
  last note, as the hardware). Presets in `presets/instrument/chip`.
* **Noise Generator.** *Add instrument… → Noise Generator*: noise as a playable instrument (8 voices,
  ADSR, velocity). **Type**: White (flat), Pink (-3 dB / octave), Brown (-6), Blue (+3), Violet (+6),
  Grey (equally loud to the ear), Velvet (sparse random impulses: **Density**), Crackle (vinyl
  clicks and hiss), Digital (sample-and-hold steps at the note's pitch: playable lo-fi buzz), Pitched
  (a resonant band at the note: **Resonance**), Wind (a drifting band, gusts: **Speed**), Ocean
  (slow swelling waves), Rain (droplets on a soft hiss). Then a resonant low pass (Cutoff, Filter
  reso, Key track) and a High pass; **Width** (one noise in the middle .. independent left / right),
  Volume. Presets in `presets/instrument/noise`.
* **Oldtimer (3-osc mono).** *Add instrument… → Oldtimer* adds a monophonic synth with the controls
  and wiring of the classic 1970s portable three-oscillator mono synth (our own implementation):
  - **Controllers**: Tune, Glide (+ Glide on), Mod mix (oscillator 3 ↔ noise), Mod wheel (how much
    of it goes through), Osc mod (pitch of oscillators 1 + 2), Filter mod, Osc 3
    control (off: oscillator 3 ignores the keys, a free LFO or drone), Keyboard 1 / 2 (the filter
    follows the keys by 1/3, 2/3, both: fully), Decay switch (release = decay), Note priority (Low as
    the original, Last, High), Bend range. Single triggering: while a key is held, new keys change the
    pitch without restarting the contours
  - **Oscillator bank**: Range LO / 32' / 16' / 8' / 4' / 2', Freq 2 / 3 (+-7 st), waveforms
    triangle, tri-saw (oscillator 3: reverse saw), saw, square, wide and narrow pulse; a little drift
  - **Mixer**: three oscillators (on + 0-10), **Feedback** (the output fed back into the mixer like
    the famous patch cable: overdrive), Noise (white / pink); pushed hard, the mixer overdrives the filter
  - **Modifiers**: a 4-pole transistor-ladder low-pass (nonlinear, 2x oversampled; Emphasis 10
    self-oscillates; the bass thins as Emphasis rises), Contour amount, filter and loudness contours
    (attack, decay, sustain)
  - **Output**: Volume, A-440 (a tuning tone). Presets in `presets/instrument/oldtimer`
* **Acid (bass line).** *Add instrument… → Acid* adds a simple monophonic bass-line synth in the
  classic style (our own design), made to go with the **Pattern** note effect: one oscillator (Saw
  or Square, bandlimited) through a resonant 4-pole low-pass that saturates softly, **Tuning**,
  **Cutoff**, **Resonance**, **Env mod** (how far each note opens the filter), **Decay** (how fast
  it closes), **Accent**, **Slide time**, **Drive**, **Volume**. Velocity 100 and up is an
  **accent**: louder, with a short filter sweep that Resonance shapes, as on the classic box: low
  resonance, a quick bright stab; high, the sweep rises more slowly and peaks some 40 ms into the
  note (the "wow"), and accents in a row build up, then settle soon after (Pattern: Accent vel. 127,
  Velocity 90). A note that starts while the previous one is held (or a Pattern
  slide) **slides** without a new attack. **Filter** picks the low-pass: **Ladder** (the default:
  round and full, sings on its own at high Resonance) or **Diode** (the kind in the classic box:
  coupled stages, leaner and more squelchy, keeps its bass with Resonance up and doesn't
  self-oscillate) or **Circuit** (the same diode filter with everything around it as in the classic
  box's circuit, after Tim Stinchcombe's analysis of it: the high passes of its coupling capacitors in
  the signal path and in the resonance loop, which take the low bass, and its resonance range; it
  follows his model within 0.1 dB, the resonance peak at the Cutoff knob, darker at low Resonance
  than the other two). Presets in `presets/instrument/acid`.
* **FM (Dexed).** *Add instrument… → FM (Dexed)*: a Yamaha DX7 — it plays DX7 voices with the sound engine of
  [Dexed](vendor/dexed-master) — the msfa engine, tuned against real DX7s, so everything a voice
  holds sounds as on the DX7 (pitch envelope, all LFO shapes and delay, keyboard rate and level
  scaling, the DX7's level and envelope curves). 16 voices:
  - **Voice** (at the top, as on Squee): the voice's name, **<** / **>** step through the bank's
    voices (on into the next bank), *Load .syx…* opens a DX7 bank or single voice from anywhere (a
    DX7 `.syx` dropped on the window also loads, when the selected channel is FM). **Bank**: a bank
    and a voice. The Voice tab's line shows its algorithm, feedback, LFO and transpose.
    228 banks ship in `resources/dx7/` (a public-domain DX7 patch collection, see
    `resources/dx7/credit.txt`). Your own `.syx` files (32-voice banks or single voices) go in
    `~/Documents/citrux-files/dx7/` (any folder below it), then
    restart Citrux (the banks are read at start). Your own sounds: save them as presets (☰ › Save)
  - **Operators** 1-6 on / off (as on the DX7, to hear parts of a voice)
  - **Engine**: Mark I (Dexed's default, closest to the DX7), Modern (msfa), OPL (a Yamaha OPL
    chip's flavour); **Volume**, **Bend range**, **mod wheel** range and targets (pitch, amp, EG
    bias); sustain pedal
  - **Poly** (off: one note at a time), **Legato** (Poly off: a key while another is held moves
    that note, no new attack; Poly on: glide only while a key is held), **Porta time** (0 = off,
    up to 2 s: a new note slides from the last one, in about that time whatever the interval; the
    DX7's own portamento, msfa). Note effects' glides (Chord's Glide, Pattern's slides) slide too.
  - pitch bend, mod wheel, sustain pedal
* **Effect (wavetable synth).** *Add instrument… → Effect* (called Wavetable before; songs and presets
  from then load as they were): two wavetable oscillators (16 voices):
  - **Header**: **Patch** (the preset's name, saved with the song; **<** / **>** step through its
    bank, **Load preset...**, **Save preset...**, **Random**) and **Bank** (`presets/instrument/wavetable`,
    shown as *effect* in the browser, and every folder in it, a folder being a bank; then its presets:
    choosing one loads it).
  - **Tables**: built in — Basic shapes (sine → triangle → saw → square), PWM, Sync, Vowels,
    Harmonics, Saw stack, and six harsh ones for dubstep / drum & bass basses: **Junkyard**
    (metallic clang: FM folded harder along the table), **Crude Math I** (a saw in fewer and
    fewer steps), **Crude Math II** (saw x synced saw: a ring-mod growl), **Crude Math III** (a
    phase-warped chirp, driven), **Nickel** (bright, a resonant peak sweeping up the harmonics),
    **Graphite** (dark, two driven saws drifting apart) — and every `.wav` wavetable under `resources/wavetables` (the Serum /
    Vital format: 2048-sample frames one after another; a Serum `clm` chunk can set another
    frame size; up to 256 frames; WaveEdit banks, 64 frames of 256 samples, such as the WaveEdit
    Online library, are recognised too). **Load...** next to each oscillator's table list opens a
    file chooser (in `resources/wavetables`) for a `.wav` table from anywhere. The window draws each oscillator's frames as a 3D stack with
    the current one highlighted
  - per oscillator: **Position** (morphs through the frames), level, octave, semitone, fine,
    **unison** 1-8 with detune and stereo spread
  - **Position envelope** (amount, decay) and an **LFO** (sine, triangle, saw, square, sample &
    hold) to the positions, pitch and cutoff; filter off / low / band / high pass with resonance
    and its own decay envelope; ADSR amp envelope, volume; velocity, pitch bend, Note Glide
  - **Porta** (as on Mono): **Poly** off makes it a mono synth (one voice, the last held key
    sounds); **Legato** (overlapping notes slide without a new attack, and only they glide) and
    **Porta time** (1 ms - 2 s) then shape the slides: reese and wobble basses, screaming leads
  - band-limited: every frame is kept in per-octave copies (1024 harmonics down to 1), so high
    notes do not alias
* **Wavetable 2** (*Add instrument… → Wavetable 2*): the wavetable synth grown up; the plain
  Effect synth above stays as it is. Its window: a header, then tabs.
  - **Header**: **Patch** (the preset's name, saved with the song; **<** / **>** step through its
    bank, **Load preset...**, **Save preset...**, **Random**) and **Bank** (`presets/instrument/wavetable2` and every
    folder in it, a folder being a bank; then its presets: choosing one loads it).
  - **Osc A / Osc B / Osc C**: the table (the built-ins and `.wav` tables of Effect, *Load...*, **From
    audio...**, **Draw**), the 3D frame view, then position, a **warp** and its amount, octave /
    semitone / fine, level, pan, unison 1-8 (detune, spread), start phase and its randomness.
    Warps: **Sync** (up to 8x), **Bend up / down / both** (the cycle squeezed to one side or to the
    middle), **Mirror** (the wave played forward then back), **PWM** (on any table), **FM** (by the
    other oscillator, at its own pitch, even when that one is muted), **Quantize** (fewer steps) and
    **Fold** (a wavefolder); C's FM comes from A. Each oscillator ends with its **Ring mod** and
    **Phase mod** amounts, both by the mod osc. Osc C starts at level 0.
  - **From audio...**: any WAV, FLAC or Ogg becomes a table: its pitch is found, then one cycle is
    taken at up to 64 points along the sound (pauses and noisy bits are skipped), so Position
    walks through the sound's changing tone. A sound with no clear pitch is cut into 2048-sample
    frames instead. The song keeps the file's path (inside Citrux's folder: relative).
  - **Draw**: 32 harmonic bars for the first frame (**Start**) and 32 for the last (**End**); the table
    morphs between them along Position. Drag to draw, right-click a bar to 0; Copy to other, Saw,
    Square, Sine, Clear. The bars are saved in the song / preset (no file).
  - **Mod osc / Sub / Noise**: the **mod osc** (sine, triangle, saw, square at the note's pitch, plus
    -24..24 semitones and fine) that only modulates: ring mod multiplies an oscillator by it, phase
    mod pushes the oscillator's phase with it (FM-like tones on any table). Then a sub oscillator (sine, triangle, square; 1 or 2 octaves down) and noise
    (dark to bright).
  - **Filters**: two, each Low pass 12, **Low pass 24** (a ladder), Band, High, Notch, **Comb**,
    **Comb inverted** (the cutoff is the comb's pitch, resonance its feedback) or **Formant** (the cutoff
    walks through the vowels A E I O U), with drive; filter 1 follows the key. **Serial** or
    **Parallel**.
  - **Env / LFO**: the amp envelope and envelopes 2 and 3 (ADSR), LFO 1 and 2 (sine, triangle, saw
    up / down, square, sample & hold, smooth random; Hz or synced to the tempo, 4 bars to 1/32 with
    triplets and dotted; restarted per note or free).
  - **Stepper**: a drawn step LFO, 16 steps of -100..100 % (drag to draw, right-click a step to 0),
    2-16 steps used (the rest are dimmed), synced (4 bars to 1/32) or in Hz, **Glide** between
    steps, restarted per note or free. It is a matrix source: gates, rhythmic filters, step pitches.
  - **Matrix**: 8 slots, each a **source** (env 2, env 3, LFO 1, LFO 2, velocity, mod wheel, key,
    random per note, the amp envelope, the stepper) to a **destination** (pitch; A / B / C position,
    warp, pitch, level, detune; sub and noise level; filter 1 cutoff / resonance / drive, filter 2
    cutoff / resonance; amp; pan; the LFOs' and the stepper's rates; the mod osc's pitch) with an amount of -100..100 %. Slot 1 starts as env 2 ->
    filter 1 cutoff at 0 %: turn it up for a filter envelope.
  - **Voice**: volume, velocity, bend range, Poly / Legato / Porta time (as on Effect).
  - 22 presets in `presets/instrument/wavetable2` (Bend Lead, Sync Sweep, Wobble Bass, Vowel Pad,
    Comb Pluck, Drawn Organ, PWM Strings, Fold Lead, Mirror Keys, Noise Riser, Sub Bass, Cello
    Morph: a table made from LMMS's cello sample; and on the stepper, osc C and the mod osc: Stepped
    Wobble, Trance Gate Pad, Step Arp, Stepped Vowels, Formant Growl, Ring Bell, Robot Lead, Phase
    Keys, Supersaw Stab, Dark Reese); ☰ presets, Randomize, Reset; every setting can
    be automated. Remote: `wavetable2 <ch> a="Saw stack" awarp=sync awarpamount=40
    mod2source=lfo1 mod2destination="a position" mod2amount=50`, `a=drawn`,
    `a=audio=/path/sound.wav`, `preset="Vowel Pad"`.
* **Presets** (`resources/presets`, the browser's *Presets* tab: instrument, effect, midi).
  - HexWave, FM (Dexed) and wavetable channels: the ☰ button at the left of the Instrument window's
    title opens **Load preset…**, **Save preset…**, **Randomize** and **Reset** (the synth's
    defaults; FM: the INIT VOICE). Presets are saved in `presets/instrument/<hexwave|fm|wavetable>`;
    an FM preset holds the whole DX7 voice, the operator switches and the Dexed settings.
    Randomize keeps the volume (FM: engine and bend range too) and stays in musical ranges.
  - Effects: **Load** / **Save** next to **Reset** in the Effects window; presets go to
    `presets/effect/<effect name>`. A loaded preset goes on the selected effect when it is that
    effect, else it is added as a new effect after it.
  - Drag a preset from the browser onto the Instrument window or the Effects window to load it
    into the selected channel.
  - Drag a MIDI file (`presets/midi`) onto the piano roll: its notes (all tracks) are added to the
    pattern shown, starting at the beat where you drop it (on the grid); the notes already there
    stay, and the pattern grows to whole bars if needed (as the Keyboard window's recorder drop).
* **Blocks** (`resources/presets/block/*.block`, the browser's Presets > BLOCK): one pattern with
  its channel's instrument and effects (not the volume / pan). Save one from the piano roll ☰ menu
  (**Save Block…**: the pattern shown, its channel's instrument and effect chain). Drag a block
  onto the **playlist**: it becomes a new channel with that instrument and effects, a new pattern
  with the notes, and a clip where it was dropped; from then on they are ordinary song parts (no
  link to the block). Samples and loops are referenced by path, like in songs.
* **Instrument window** (F3, double-click a rack row, or the toolbar button) — always
  for the selected channel:
  - SoundFont: the channel's **SoundFont** file, the **Preset** list (that file's presets) and an
    optional **Envelope** (Attack / Decay / Sustain / Release) that replaces the presets' own volume
    envelopes; moving a stage turns it on, double-click a name for its default
  - Sample: the file and **Choose…**, the waveform (drag the START / END markers) and the
    sampler options below
  - previous / next preset or WAV: the ▲▼ on the rack row, or ←/→
  - presets can also be picked in the browser's *Presets* tab, samples in its *Samples* tab
* **Audio Clips**: drag a sample from the browser's Samples tab onto the playlist: it becomes an
  audio clip and shows in the **Audio clips** window (toolbar, F2; it opens on a drop). The clip
  plays the file from its start; the playlist draws it as the sample's waveform (an arrow and the
  name in its header), and it keeps the sample's length when the tempo changes. Audio clips are not
  in the Channel rack, the Mixer or the pattern lists. Each row of the Audio clips window: the name
  (click: edit it in the Instrument window: **Fade in**, **Fade out**, **Rev**, **Start** / **End**,
  the clip follows the trim), its **volume** (wheel, Shift = fine, double-click = 0 dB), **Mixer**:
  where it plays, **[00] Master** (default) or a channel **[01]..[32]** (into that channel's input,
  before its effects: its fader, pan, sends, mute and solo then apply; e.g. several vocal clips into
  one channel with EQ and reverb), **M** (mute) and **×** (remove, with its clips on the playlist).
  In the browser's Samples tab a click only selects a sample (its length and format show below, the
  **▶** button there plays it, click again to stop; double-click plays it too); to load it, drag it onto
  a channel's rack row or the Instrument window. A click never changes a channel's instrument.
  **Record** (the red button in the window's toolbar): records what plays, the master output after
  its effects and fader (not the metronome), until you press it again; the take becomes a new audio
  clip **clip_N** (the file: `~/Documents/citrux-files/samples/recordings/clip_N.wav`, 24-bit; also
  in the browser under "my samples"). It is not put on the playlist: the window's ☰ menu > **Send to playlist** puts the selected clip
  (click its name) there at the playhead, on the first free track (or drag the file from the browser).
  Remote: `clip_record start` / `clip_record stop`.
* **Slicer** (Add instrument… > Slicer): a beat slicer. **Choose…** a WAV loop (or drag one from
  the browser's Samples tab onto the Slicer channel): it is cut at its transients
  (**Slice by** Transients with **Sensitivity**, or an even 1/4, 1/8 or 1/16 grid), the loop's
  **Beats** (and so its tempo) are guessed and can be changed. Slice 1 plays on C4, slice 2 on C#4
  and so on. Click a slice in the waveform to select and hear it; **Reverse slice** plays it
  backwards. **Dump to piano roll** writes the slices into the channel's pattern at their places,
  so the pattern plays the loop; move the notes around for new grooves. **Pitch**, **Fit to
  tempo** (the play speed follows the song tempo against the loop's, like tape), **Attack** /
  **Decay**, **Declick** (short fades at the slice edges), **Play to end** (run on past the slice
  while the key is held), **Gate** (stop on key release; off = the whole slice), **Volume**.
* **String** (Add instrument… > String): a plucked-string synth, a waveguide string model (our own):
  the string is a delay line read with cubic interpolation (every note in tune), with a loss
  filter and a loop gain per round trip; the pluck is a noise burst one period long.
  - **String**: **Decay** (how long it rings), **Color** (dull / woody to bright / metallic: the
    pluck and the damping), **Position** (where it is plucked: near the bridge bright and nasal, in
    the middle round and hollow), **Stiffness** (the overtones go sharp, as on steel and piano wire;
    the fundamental stays in tune), **Tension** (a hard pluck starts sharp and settles).
  - **Play**: **Norm** (every note rings for Decay; off: low notes ring longer, high notes shorter),
    **Gate** (releasing the key damps the string, in **Release**; off: every note rings out),
    **Velocity** (how much a harder pluck is louder and brighter).
  - **Sound**: **Widen** (left and right are two strings a little apart), **Body** (None, Guitar,
    Harp, Koto, Mandolin: the body's resonances on the strings) and **Body amount**, **Volume**.
  - 16 voices; a key played again plucks its string while it still rings; pitch bend.
  - Presets in `presets/instrument/string` (nylon guitar, steel guitar, harp, koto, mandolin,
    pizzicato, classic pluck, piano wire, dark bass pluck, bright bell string); ☰ menu: load /
    save / randomize / reset.
* **Pad** (Add instrument… > Pad): an FFT-based additive synth (the PADsynth idea by Nasca Octavian
  Paul; our own code, `src/audio/PadSynth.*`). Its 16 partials are not single sine lines but
  **bands** of frequencies, drawn into one long spectrum with random phases and turned into a
  seamless loop by an inverse FFT: the sound of many slightly detuned voices (strings, choirs,
  glass, drones), at no cost while playing. One loop per octave (no aliasing on high notes).
  - **Partials**: draw the 16 bars (or Sine, Saw, Square, Organ, Choir, Glass, Clear).
  - **Width** (cents: 5 clean, 40 lush, 150+ noisy), **Width scale** (100 %: the same width in cents
    up the series; less: cleaner highs, more: airier), **Profile** (Gauss smooth, Flat even, Twin:
    two close peaks, a slow beating), **Stretch**, **Brightness**, **Odd / even**, **Stereo** (left and
    right from different phases: wide), **Length** of the loop (Short / Medium / Long).
  - Two sets of bars, **A** and **B** (as in Additive): **Morph** blends them, **Morph env** / **Morph
    time** move it during each note. B's loops share A's random phases, so the blend moves every
    frequency's level (one sound turning into the other, not a crossfade); they are built only while
    Morph or Morph env is in use.
  - **Attack**, **Decay**, **Sustain**, **Release**, **Velocity**, **Volume**: these act at once; a sound
    change rebuilds the loops in the background (a fraction of a second; an export waits for them).
  - 16 voices, each starting at a random point of the loop; pitch bend. Presets in
    `presets/instrument/pad`. Remote: `pad <ch> shape=choir shape_b=glass morphenv=100 width=60 attack=900`.
* **One** (Add instrument… > One): a classic two-oscillator virtual-analog synth that plays
  **Synth1 `.sy1` patches**. Its engine is oxo_synth2's (`vendor/oxo_synth2`, MIT): a clean-room
  recreation of that freeware synth, tuned against renders of the original, so the thousands of free
  patches on the web sound as intended. The Instrument window in tabs:
  - **Osc**: osc 1 (sine / saw / pulse / triangle, detune, FM by osc 2, a sub oscillator), osc 2
    (saw / pulse / triangle / noise, pitch, fine, key track, **sync**, **ring mod**), their mix, pulse
    width, key shift, fine tune, phase.
  - **Filter**: LP 12 / LP 24 / HP 12 / BP 12 / LP DL, cutoff, resonance, env amount, key track,
    saturation, velocity, its ADSR. **Amp**: ADSR, gain, velocity, pan, volume.
  - **Mod**: the mod envelope (osc 2 pitch, FM or pulse width: the classic sync sweep) and two LFOs
    (to osc 2, both oscillators, filter, amp, pulse width, FM or pan; tempo / key sync).
  - **Voice**: poly / mono / legato, polyphony, portamento, bend range, **unison** (2-8 voices,
    detune, pan spread, pitch), the **arpeggiator**, the mod wheel's two routings.
  - **Effects**: its own effect (two distortions, digital distortion, decimator, ring mod,
    compressor, four phasers), EQ, delay and chorus: part of the patch, as many patches need them.
  - **Patches**: *Load .sy1…*, *Save .sy1…* (loads back into Synth1 and its recreations), and **<** /
    **>** step through the other `.sy1` files in the same folder (a bank is a folder of them). A `.sy1`
    dropped on the window loads into the selected One channel (or a new one). Old-version patches
    are converted as the original does.
  - **Bank**: two lists under the patch name, a bank and its patches; choosing a patch loads it. Every
    folder of `.sy1` files in `resources/sy1` or `Documents/citrux-files/sy1` is a bank. Five free
    banks ship (358 patches, see the credits): AZur Studio 1, 2 and 3 (basses, leads, pads, FX),
    Christoph Mueller's Synthhunter and Lunatique's (arps, pads, keys, bells, basses).
  - 15 presets of our own in `presets/instrument/one` (leads, basses, pads, bells, an arpeggio, a
    wobble); ☰ presets, Randomize (the sound; voice, effects and volume stay), Reset (the init saw).
    Every setting can be automated, except Polyphony and the mod wheel's routing.
    Remote: `one <ch> sy1=/path/patch.sy1`, `one <ch> bank=Lunatique patch=3` (a name or a number),
    `sy1_banks` / `sy1_banks Lunatique` (the banks, a bank's patches),
    `one <ch> preset="Acid Bass" cutoff=50 playmode=mono`.
* **Squee** (Add instrument… > Squee): an 80s digital-wavetable synth in the style of the
  three-oscillator machines of that era (the ESQ-1 / SQ-80 class), and it **loads their program dumps**
  (`.syx`, one program or a bank of 40), so the thousands of free programs on the web play. Its 75 waves
  are made here from their descriptions (single cycles stored as 8-bit, noise loops, one-shot attacks
  such as plucks, chiffs and drum hits); none is sampled from any instrument. Settings keep the
  classic numbers (levels -63..63, times 0..63, cutoff 0..127) so programs load as they are. In tabs:
  - **Osc 1 / 2 / 3**: wave, octave, semitone, fine; two pitch modulations and an amplifier (level, on,
    two level modulations) each. A modulation is a source (LFO 1-3, Env 1-4, Velocity, Velocity 2,
    Keyboard, Keyboard 2, Mod wheel, Pedal (CC 4), Breath (CC 2)) and an amount -63..63.
  - **Filter**: a 4-pole low pass, cutoff (a note number), resonance, key tracking (63 = the cutoff
    follows the keys), two modulations; the final level, pan and its modulation, saturation, Muffle.
  - **Env**: four envelopes (three levels, four times, velocity to level, velocity to attack, key to
    decay, 2nd release: a slower release that ends in a long tail); envelope 4 is the amp. **LFO**: three (triangle / saw / square / noise, rate, depth from L1
    to L2 over the delay, a depth source such as the mod wheel, reset, humanize).
  - **Voice**: Waves (Built-in or Sampled, below), sync, AM (osc 1 by osc 2), osc / envelope / voice
    restart, mono with glide, Cycle (the envelopes loop, no sustain), bend range, volume.
  - **Sampled waves** (optional, local only; nothing ships): recordings of the 75 waves in
    `Documents/citrux-files/squee/waves`, read the first time a Squee plays. `wNN-KK-loop.wav` is a loop and
    `wNN-KK-shot.wav` a one-shot of wave NN played at key KK; `wNN-KK.wav` (1024 frames) is a single cycle.
    A wave can have several KK: a key plays the one at or below it. With **Waves: Sampled** (the default)
    a wave with files plays them, any other the built-in one; songs keep the switch, so a song made with
    a sampled set sounds different where the set is missing.
  - **Programs**: *Load .syx…* (a dump; a `.syx` dropped on the window also loads into the selected
    Squee channel, or a new one), and **<** / **>** step through the bank's programs, on into the
    next bank. The **Bank** list holds every `.syx` under `Documents/citrux-files/squee` (folders too);
    choosing a program loads it. No programs ship: put your banks there.
  - **Banks and sampled waves**: both can be found at
    [github.com/damir-sijakovic/sq80-data](https://github.com/damir-sijakovic/sq80-data); copy them
    into `Documents/citrux-files/squee` (the waves into its `waves` folder).
  - 21 presets of our own in `presets/instrument/squee` (keys, strings, choir, leads, basses, plucks,
    bells, organ, brass, drones); ☰ presets, Randomize (a new sound; voice settings and volume stay),
    Reset (a plain saw). Every setting can be automated. Songs keep the sound, the program's name, its
    bank and number.
    Remote: `squee <ch> syx=/path/bank.syx patch=5` (a name or a number), `squee <ch> patch=6` (the same
    bank), `squee_bank /path/bank.syx` (its programs), `squee <ch> preset="Glass Keys" cutoff=70 mono=on`.
* **Guitar** (Add instrument… > Guitar): Revitar 2's physically modelled guitar (by C. Lawrence
  Zitnick III; github.com/SwooshyCueb/Revitar2, MPL-2.0; its synthesis is in
  `src/audio/GuitarSynth.*`). Six strings, each up to 120 masses joined by springs; a pick pulls a
  string and lets go; frets the string slaps against; a pickup reads the strings; a body of 20
  resonances, and the strings and the body ring into each other. Notes 12-96.
  - **Header**: **Patch** (the preset's name, saved with the song; **<** / **>** step through its
    bank, **Load preset...**, **Save preset...**, **Random**) and **Bank** (`presets/instrument/guitar` and every
    folder in it, a folder being a bank; then its presets: choosing one loads it).
  - **Pick**: **Pick position** (near the bridge: bright), **Pick width**, **Pick stiffness**,
    **Pick speed**, **Pick noise** (the click of the pick, and a slower pluck), **Pick volume**.
  - **String**: **String type** (how the pick catches), **String damping**, **Bridge damping**
    (slightly out-of-tune overtones: a richer sound), **Palm mute** and **Palm position**, **Slap**
    (against the frets), **Sustain** (off: the key up mutes the string), **Tuning** (±100 cents).
  - **Body**: **Body** 1-6, **Body level**, **Sympathetic** (the strings ring along),
    **Pickup position**, **Volume**.
  - **Play**: **Mode** Poly (any free string), Mono (one string: notes slide into each other, or
    hammer-ons when **Slide** is under 20%), Chord (a key strums a chord on six strings);
    **Vibrato** and **Vibrato rate** (it grows in after the pick).
  - **Chord**: **Chords** Shapes (24 shapes from the key played: Major, Minor, Power, 7th, 9th,
    Aug, Dim, slash chords…) or Keys (each key a fixed chord: C, Dm, D, Em … from C3; power
    chords from C4); **Chord**; **Strum speed** (follows the tempo); **Strum** Up, Down or
    Alternate.
  - 48 presets from Revitar's bank in `presets/instrument/guitar` (CLN- acoustic, ELCT- electric:
    put a distortion / amp after them, FX-, BAS- bass). Remote: `guitar <ch> preset=elct-rawk-solo mode=mono`.
* **Mono** (Add instrument… > Mono): a monophonic bass / lead synth, last-note priority, PolyBLEP
  oscillators (clean low notes). Its window: a header, then tabs (Osc, Porta, Amp, Filter, FX).
  - **Header**: **Patch** (the preset's name, saved with the song; **<** / **>** step through its
    bank, **Load preset...**, **Save preset...**, **Random**) and **Bank** (`presets/instrument/mono` and every
    folder in it, a folder being a bank; then its presets: choosing one loads it).
  - **Oscillator**: Pitch, Wave (saw -> pulse), Width (pulse width), an oscillator LFO (synced
    1/32-4 bars or free) with amounts to pitch / wave / width, Sub osc (square, one octave down),
    Saw 2 and Detune (a second saw a few cents up: a fat unison bass).
  - **Porta**: Legato (overlapping notes glide, no new attack; a separate note jumps) and Porta time.
  - **Amp**: Gain, Velocity, Attack / Decay / Sustain / Release.
  - **Filter**: 24 dB/oct ladder, **Filter mode** Low pass or High pass (resonant too), with Cutoff,
    Resonance (self-oscillates at the top), Drive, Key track, Velocity, Envelope (-100..+100 %) and
    its own LFO (synced or free). The Envelope follows the amp ADSR, or with **Use amp ADSR** off the
    filter's own: Filter attack / decay / sustain / release.
  - **FX**: Mod (stereo chorus turning into a flanger: Depth, Color) and output Drive.
  - Presets in `presets/instrument/mono` (deep-sub, acid-line, reese, pluck-bass, funky-square,
    wobble, pwm-bass, slide-lead, distorted-bass, flanged-bass); ☰ menu: load / save / randomize / reset.
* **Granular** (Add instrument… > Granular): a sample played as a cloud of grains (short windowed
  slices) at the notes' pitches. Load it with Choose…, or drag one from the browser's
  Samples tab. The waveform shows **Position** (click or drag on it to set it), the **Spray** area
  and where the grains are now. **Scan** moves the position while a note is held (%/s; 0 =
  frozen), **Spray** scatters it, **Grain size**, **Density** (grains a second), **Pitch spread**
  and **Pan spread** (random per grain), **Reverse** (the chance a grain plays backwards),
  **Attack**, **Release**, **Root** (the key that plays the sample at its own pitch), **Volume**.
  8 voices, up to 64 grains each. All of it can be automated and modulated (an LFO or Random on
  Position is the classic granular move). Built to grow: new grain features come as new settings.
* **Additive** (Add instrument… > Additive): a sound built from 16 sine partials (harmonics) per
  note. The bars are their levels: drag across them to draw (1 = the note, 2 = an octave up, 3 = an
  octave and a fifth, ...), right-click a bar to turn it off; or start from a shape: **Sine**,
  **Saw**, **Square**, **Triangle**, **Organ** (octaves and fifths), **Bell**, **Clear**. Then
  **Stretch** (the partials off the harmonic series: bells, metal), **Brightness** (tilts the levels
  up / down the series), **Odd / even** (- = odd partials only, hollow; + = even only), **Damping**
  (the higher partials die away sooner: plucks, mallets), ADSR, **Velocity**, **Volume**. Two sets
  of bars, **A** and **B** (the one you draw is filled, the other outlined; shapes go to the one you
  draw, **Copy to other** copies it): **Morph** blends them partial by partial (0 % A, 100 % B) and
  the Morph envelope moves it during each note (**Morph env** how far, ±; **Morph time** how long),
  so a note can turn from one sound into the other. 8 voices;
  partials above the audible range are left out (no aliasing). Every setting, each partial too,
  can be automated and modulated; ☰ presets, Randomize, Reset. Remote:
  `additive <ch> shape=saw partials=100,50,33 shape_b=organ morph=0 morphenv=100 morphtime=2000 ...`.
* **Spectral** (Add instrument… > Spectral): a sound you paint, like in a paint program. The
  picture (256 x 256) is the sound: left to right is time, bottom to top pitch (the bottom row is
  the note you play, the top **Range** octaves above, with octave lines), brightness is loudness
  (48 dB from the faintest dot to white). A note sweeps across the picture (the green lines show
  where the playing notes are) and plays every painted row as a sine, so each key plays the same
  picture from its own pitch, chords too. Paint tools: **Brush**, **Line** (from where you press to
  where you let go: glides, sweeps), **Harmonics** (paints the note's harmonics above the brush,
  each quieter: one stroke, a full tone), **Spray** (scattered dots: noise, air), **Smudge**
  (blurs); right-drag erases with the same tool. **Size**, **Edge** (hard / soft / very soft),
  **Strength** (how bright it paints). **Undo** / **Redo** (Ctrl+Z / Ctrl+Shift+Z over the
  picture). Starting pictures: **Organ**, **Bell**, **Sweep**, **Pad**, **Riser**, **Clear**; **Load
  picture...** turns a PNG / JPG / BMP / GIF into sound (its brightness; its top the highest pitch).
  Settings: **Sync** Time (**Length** 0.05-30 s for one sweep) or Tempo (**Beats** 1/4 beat .. 16
  bars); **Loop** Off (the picture once, then the note ends), Whole (round and round), Section
  (**Loop start** .. **Loop end** while the key is held, then on to the end: sustained pads with an
  attack and a tail); **Tone / Noise** (each row a pure sine or a narrow band of noise: breath,
  wind); **Harmonic snap** (rows are ~1/4 semitone apart: a row within half a row of a harmonic of
  the note plays it exactly in tune); ADSR, **Velocity**, **Volume**. 8 voices; rows above the
  audible range are left out. The picture is saved with the song and in ☰ presets; Randomize picks
  a starting picture and settings. Remote: `spectral <ch> shape=bell length=1.5 loop=0 ...`.
* **Vocal** (Add instrument… > Vocal): human-like voice sounds sung at the notes' pitches, chords
  too, by the MBROLA diphone synthesizer (vendor/MBROLA-master, AGPL-3.0). No words: pick a
  **Sound**: Aah, Ooh, Eeh, Oh, Eh, Uh, Mmm / Nnn (hums), La, Loo, Da, Doo, Ba, Ma, Wah, Ya, Ha,
  Ahm, Ooh-Aah, Doo-wah, or **Random syllables** (each note a random consonant + vowel, scat-like).
  The vowel holds while the key is down (it loops, seamless) and the ending follows the release.
  **Formant** (a lighter / deeper voice at the same pitch), **Vibrato** (depth, rate, delay),
  **Drift** (a singer's slight pitch wandering), Attack, Release, Poly, Volume.
  One voice is included: **us1** (American English, male; `resources/voices/us1`, with its own
  licence in `license.txt`). More voices: download them from github.com/numediart/MBROLA-voices
  (the file in `data/<name>`) into `~/Documents/citrux-files/voices/` (any folder below it; each
  has its own licence) and pick one under **Voice**. A new Vocal channel takes the first voice
  found. Remote: `vocal <ch> voice=us1 sound=ooh formant=3`.
* **Drum Sampler** (Add instrument… > Drum Sampler): 16 pads, a sample each (WAV / FLAC / Ogg). The
  selected pad's waveform on top, the pads 4 x 4 below: pad 1 (top left) plays on the **Starting
  note** (C3 by default, C1..C7), the next pads on the semitones above it, left to right, row by
  row. Click a pad to select and hear it (red frame: selected; a pad lights while it plays). Drag
  a sample from the browser's Samples tab onto a pad (a click in the browser or Choose... loads
  into the selected pad; Clear empties it). One-shot: a hit plays the whole sample, the same pad
  again restarts it. Per pad: **Volume** (dB; the bottom is silent), **Pitch** (+-24 semitones),
  **Pan**, **High pass**, **Low pass** (12 dB). Velocity scales the volume. Songs keep the samples'
  paths. Remote: `drumsampler <ch> pad=N sample=path volume= pitch= pan= highpass= lowpass= startingnote=C3`.
* **Drum Synth** (Add instrument… > Drum Synth): a drum machine of 48 synthesized pads, our own
  engine (no samples); the default kit plays every General MIDI drum sound (keys 35-81). Every hit is synthesized live, analog drum-machine style, so harder hits
  are louder, brighter and snappier (by the pad's Velocity) and each hit differs a little.
  - **Pad**: pick a pad in the list (number, name, key, model); **Play** hears it; the piano roll
    shows the pad names on their keys and notes.
  - per pad: **Model**, **Key** (a General MIDI drum key 35-81, shown with its GM name, or None;
    two pads on one key play together), **Level**, **Pan**, **Tune**, **Decay**, **Tone**, **Snap**,
    **High pass** (12 dB/oct, 20 Hz = off: thinner snares and claps, no low end in hats and
    percussion), **Drive**, **Velocity**, **Choke** group (a hit fades the others of its group: open / closed
    hats, mute / open congas, whistles, guiros, cuicas, triangles; 8 groups). Changing the Model sets its usual Decay. Double-click a name: its default; right-click
    it: an automation lane for that pad (all but Model, Key and Choke).
  - models (Tone / Snap mean what fits each):
    - **Kick**: a sine with a fast pitch drop (Tone: how far) and a click (Snap)
    - **Snare**: two tones (185 / 330 Hz) and band-limited noise (Tone: noise brightness, Snap: noise against tone)
    - **Clap**: band-passed noise in three quick bursts, then a tail (Snap: sharper bursts)
    - **Closed hat**, **Open hat**, **Cymbal**: six detuned square waves (the classic analog
      metal) and noise through a wide band pass, plus a little of the middle (Tone: brightness,
      Snap: noise against metal)
    - **Tom**: a sine with a small pitch drop and a burst of skin noise (Snap)
    - **Rim**: two short tones (900 / 1500 Hz) and a resonant noise click
    - **Cowbell**: two squares (545 / 1045 Hz) through a band pass
    - **Shaker**: high-passed noise with a soft attack (Snap: a shorter attack)
    - **Clave**: a short bright tone; **Zap**: a sine falling fast from high
    - **Conga** (bongos too): a sine with a quick pitch drop, two skin overtones and a slap (Snap); muted = a short Decay
    - **Timbale**: a ringing metal shell (three tones, 1 : 1.95 : 2.76, Tone = how much ring) and shell noise (Snap)
    - **Bell** (agogo, ride bell, triangle): four inharmonic partials, the higher ones shorter (Tone: brighter)
    - **Tambourine**: high jingles in short shakes; **Whistle**: a held tone with trill (Snap) and breath (Tone)
    - **Guiro**: a scrape of clicks (Snap: faster) rising and falling over Decay; **Wood block**: two resonant modes
    - **Cuica**: a pitch rising and falling (Snap: how far) with a nasal harmonic; **Vibraslap**: a slowing rattle
  - a new Drum Synth starts with every General MIDI drum: pads 1-16 the common ones (kick 36, side
    stick 37, snare 38, clap 39, closed / pedal / open hat 42 / 44 / 46, electric snare 40, toms 45 /
    47 / 50, crash 49, ride 51, cowbell 56, maracas 70, claves 75), pads 17-47 the rest (bass drum
    35, floor toms, china, ride bell, tambourine, splash, crash 2, vibraslap, ride 2, bongos, congas,
    timbales, agogos, cabasa, whistles, guiros, wood blocks, cuicas, triangles), pad 48 a spare zap;
    so GM drum MIDI files play right. The kit's sounds were fitted (pitch, decay, spectrum over
    time) to the classic digital drum machine samples in `resources/samples/drums`.
  - ☰ menu: load / save kits (`presets/instrument/drumsynth`), randomize (the same kit, other
    sounds), reset (the GM kit).
* **Sampler channels.** Any channel can play a WAV, FLAC or Ogg Vorbis file instead of a SoundFont preset. Load
  one from the *Samples* browser tab (`resources/samples`), or drop a `.wav` / `.flac` file on the
  window; it goes to the selected channel. (FLAC is decoded by our own reader, `src/audio/Flac.cpp`:
  every standard FLAC, 4-32 bit, mono / stereo; Ogg Vorbis by stb_vorbis, `src/audio/Ogg.cpp`.) The Instrument window shows the sampler settings:
  - **Root**: the key that plays the sample at its own pitch (default C4); other keys repitch it
  - **1-Shot**: off (default) = the sample stops when its note ends (it fades over Release), on = it
    plays to its end whatever the note length (drum hits)
  - **Loop** (toggle): Start..End repeats while the note is held; at note-off it releases (even
    with 1-Shot). Remote: `sample <ch> <path> loop=1`
  - Cut (remote only, `sample <ch> <path> cut=1`): a new note stops the sample still playing (a
    ~5 ms fade; like a hi-hat choke)
  - **Rev** (reverse), **Att** / **Rel** (attack / release), **Start** / **End** (trim, Shift+wheel = fine)
  - ←/→ (or the ▲▼ arrows) step to the previous / next WAV in the same folder
  - the waveform: drag to select a range (a click clears it); Shift + left-click sets **Start**
    there, Shift + right-click **End**
  - ☰ menu: **Fade In** / **Fade Out** / **Delete selection** (on the selected range) and
    **Normalize** (the selection, or the whole sample: its peak to -0.1 dBFS). Your own files (in
    Documents/citrux-files) are changed in place; other samples get an edited copy in
    citrux-files/samples/edited
  The sampler reads 8/16/24/32-bit PCM and 32/64-bit float WAVs, mono or stereo.
* **Modulation FX.** Before the note effects a channel can have modulators: they make no sound
  and move one slider of the channel all by themselves. In the Effects window pick its **Type**
  (Instrument, Midi FX, Effects) and **Slider** (the instrument's, a note effect's or an effect's);
  **Min** / **Max** set the part of the slider's range it moves through. A slider moved by a
  modulator has an orange name; it cannot also be automated (and an automated slider is not offered
  to modulators). Removing a modulator (or picking another slider) puts the slider back where it
  was. Remote: `fx_add <ch> lfo target=hex:3:8` (targets as `auto_targets` names them).
  - **LFO**: Shape (sine, triangle, saw up / down, square), Rate (Hz) or Sync (4 bars .. 1/32, on
    the song position), Retrigger (each note restarts it), Phase.
  - **Random**: a new random value each period, Step (jumps, sample & hold) or Smooth (glides);
    Rate or Sync.
  - **Env Follower**: the loudness of this channel or another (Source): Attack, Release, Gain,
    Invert (ducking). E.g. the kick opens a pad's filter.
  - **Steps**: 8 / 16 bars you draw (right-click: 0), Step 1/4 .. 1/32 on the tempo, Glide.
* **Note effects (MIDI effects).** A channel's chain starts with note effects, which change the
  notes before they reach the instrument: your keys / MIDI / piano roll → **Note FX** → instrument
  → **Audio FX** → mixer. They are listed in their own section of the Effects window (and are not
  allowed on the master); the order is the processing order. What you record is what you play.
  - **Arpeggiator**: Rate 1/4 … 1/32 (with triplets, tempo-synced; on the song's beat grid while it
    plays), Pattern Up / Down / Up-Down / Down-Up / Random / As played / Chord, Octaves 1-4, Gate,
    Swing, Velocity (as played or fixed), Latch (keeps playing after you let go)
  - **Pattern**: a 16 / 32-step bass-line sequencer. A key starts it from step 1, another key
    restarts it; letting go stops it at once (**Latch**: it runs on until the next key). **Mode**
    Transpose: the key is the root (step note C = the key); Fixed: the steps play their own notes
    from **Base** (C1 .. C6). **Sync** (Key held, while the song plays): the steps land on the song's
    step grid (Rate, Swing) instead of counting from the key; step 1 waits for the next grid step, or
    plays at once when the key came less than a quarter step late. **Trigger**: Key held (as above, the default), Song plays (the steps
    follow the song position, locked to the bars) or Always (runs while stopped too); in those two
    a key sets the root in Transpose (middle C before any), and in Fixed keys pass on to the
    instrument. Presets keep the Trigger and Sync. Each step: **Note** (C .. B, C hi), **Octave** (down / up),
    **Accent** (Accent vel. instead of Velocity), **Slide** (glides into the next note without a
    new attack: use a mono / legato instrument, e.g. HexWave with Poly off), **Time** (note, tie,
    rest). Rate 1/8 .. 1/32 with triplets and Swing (song tempo), Gate, Slide time. The grid: drag
    a note up / down (or the wheel), click Octave / Time to cycle (right-click: back), click or
    drag across Accent / Slide; buttons 1-16 / 17-32, Clear, Random (a new line every click: a random scale, density, octave range, accents and slides, sometimes a short motif repeated with variations), shift < >. Presets: acid lines
  - **Note Circle**: a generator. Piano keyboards are bent into rings, one octave per ring, with
    the lowest octave innermost. You draw shapes on a disc that turns over the rings like a record,
    in time with the song. A key plays while a shape covers it, so shapes sweeping across the keys
    make arpeggios, rolls and held chords.
    - **Rings**: 2-6.
    - **Lowest**: the inner ring's octave, C1 .. C7.
    - **Turn**: the time of one turn, 1/2 bar .. 16 bars.
    - **Direction**: clockwise or counter-clockwise.
    - **Offset**: the disc's angle.
    - **Trigger**: Song plays; Key held (runs while a key is down, transposed from C4); or Always
      (runs even when the song is stopped).
    - **Quantize**: notes start and end on the grid (1/32 .. 1/4), or Off (the moment a shape
      arrives).
    - **Velocity**.
    - **Max notes**: how many keys play at once; the most covered keys win.

    The view's tools are **Brush**, **Line**, **Box**, **Disc** and **Erase**. Left drag draws,
    right drag erases, and the wheel or **- / +** sets the brush size. **Random** makes a few
    blobs, arcs and spokes; **Clear** empties the disc. The drawing is saved with the song and in
    effect presets.
  - **Drum Circle**: a step sequencer drawn as a circle, made for quick techno drums. Each ring is
    one note, and the outer ring is the first. Each sector is a step, clockwise from the top. A
    marked cell plays its ring's note when the playhead passes. It works with any instrument (Drum
    Synth, a GM drum kit, a sampler, a synth). The rings start on General MIDI drum keys: kick,
    clap, snare, closed hat, open hat and ride.
    - **Steps**: 8 / 16 / 32.
    - **Rate**: 1/8 .. 1/32, with triplets.
    - **Swing**, **Gate**, **Velocity**.
    - **Accent vel.**: the velocity of accented cells.
    - **Trigger**: Song plays (follows the song position, and keys still reach the instrument) or
      Key held (a key starts it from step 1; letting go stops it).

    In the view, left click or drag marks and clears cells, and right click accents a cell. Each
    ring has a note button: the wheel or a vertical drag changes its note, Shift + wheel by an
    octave. The buttons on top are **< >** (shift the beat by a step), **Random** (a new groove,
    each ring playing its usual part) and **Clear**. Presets: four on the floor, techno basic,
    rolling hats, minimal, broken beat, electro, hard techno (32), breakbeat, eight-step pulse.
  - **Route**: brings another channel's notes into this channel's note chain, so one sequencer
    (Drum Circle, Note Circle, Pattern, a piano roll) can play several instruments.
    - **Source**: the channel to take notes from. The list never offers a channel that would make
      a loop: this channel, or one that already takes notes from it (directly or through others).
    - **Tap**: Chain end (what the source's instrument plays), Input (its notes before its note
      effects) or After note fx 1-8. The effect status shows which effect that is.
    - **Mode**: Merge (the routed notes join this channel's own) or Replace (only the routed ones).
    - **Low key / High key**: only the source's notes in this range, e.g. just the kick (C-2 / 36)
      to a bass synth.
    - **Transpose**.

    The routed notes go on through this channel's note effects after Route (Arpeggiator, Chord,
    Scale ...). The source keeps playing its own instrument. A muted source still sends notes, so
    it can act as a silent "sequencer channel". Sources run first in each audio block, so routed
    notes arrive with no delay.
  - **Note Delay**: a latency. Every note (and pitch bend) comes out later by a set time and
    nothing else changes. The channel plays a little behind, for a laid-back feel or to line up a
    layer.
    - **Sync**: Time (ms) or Tempo.
    - **Time**: 0-2000 ms.
    - **Division**: 1/64 .. 1 bar, with triplets and dotted values.

    There are no negative times (a note can't come out before it is played). Notes start at audio
    block boundaries, so the delay is rounded to the nearest block (about 5 ms). Presets: laid
    back 15 ms, behind 30 ms, lazy 60 ms, 1/32, 1/16 and 1/8 late.
  - **Recorder**: records the notes that reach it and passes them on unchanged. Put it after a
    generator (Drum Circle, Note Circle, Pattern, Arpeggiator, Chord ...) to keep what it played as
    real notes, or first in the chain to record what you play.
    - **REC** starts a new take, **STOP** ends it, **CLEAR** empties it.
    - **Drag to piano roll**: drag the handle onto the piano roll, and the recording becomes notes
      in the pattern shown, where you drop it (undoable; the pattern grows to whole bars if needed).
    - **Start**: Now (from the REC click), First note (it waits; the first note lands on beat 0) or
      With the song (it waits for the song to play and stops with it; times count from the bar the
      song started in, so the groove keeps its place in the bar).
    - **Length**: Free, or 1-16 bars (then it stops by itself).
    - **Quantize**: Off or 1/32 .. 1/4, the note starts on dropping.

    The view shows the take as a small piano roll, with the playhead while recording.
    - **Open in**: Player adds a Player right after the Recorder that holds the recording
      (quantized as set) as its clip.
  - **Player**: plays a looped clip of notes from its own small piano roll.
    - **Editing**: click to add a note (drag while adding to make it longer), drag a note to move
      it, drag its right edge to change its length, right-click to delete it. **CLEAR** empties it.
    - **QUANTIZE** moves the note starts onto the **Quantize** grid (1/32 .. 1/4, default 1/16).
    - **Drag to piano roll**: drag the handle onto the piano roll, and the clip becomes notes in the
      pattern shown, where you drop it (undoable; the pattern grows to whole bars if needed), or onto
      another Player to copy it there.
    - **Drops**: drop a .mid file on it (from the file manager or the browser), or the Recorder's
      handle; the notes replace the clip.
    - **Trigger**: Song plays (the clip loops with the song), Key held (it starts with the key you
      press, transposed by how far the key is from C4, and stops when you let go) or Always.
    - **Length**: Auto (the clip rounded up to whole bars) or 1-32 bars. **Transpose**: -24..24.
    - Remote: `notes=start,length,key,vel;...` sets the clip, `midi=path.mid` loads a file.
  - **Step Sequencer**: eight lanes, each a key played on its own grid of 1-16 steps at its own
    rate, so lanes of different lengths run against each other (polyrhythms: 3 steps against 4).
    - Per lane: **Key**, **Rate** (1/32, 1/16T, 1/16, 1/8T, 1/8, 1/4T, 1/4, 1/2, a bar), **Steps**
      (1-16), **Velocity** and **Swing** (every second step later, or earlier when negative, by up
      to half a step): drag them up / down or use the wheel (Shift: an octave, 10 %); double-click
      for the default.
    - The steps: click turns one on / off, right-click makes it soft (half the velocity, a small
      square); dragging paints. The step playing shows white.
    - **←** / **→** rotate the lane's steps, **Flip** reverses them, the **dice** makes random ones,
      **×** clears them.
    - **Trigger**: Song plays (the lanes count from the song's start) or Always (its own clock while
      the song is stopped). **Gate**: how long a note holds, % of its step. Keys you play pass on.
    - A new one plays General MIDI drums (kick, snare, clap, hats, toms, crash) with a basic beat.
      In a narrow Effects window each lane takes two lines (the values, then the steps).
    - Remote: `lanes=key,rate,steps,velocity,swing,cells;...` (rate 0-8, cells a digit per step:
      0 off, 1 on, 2 soft), the lanes from the bottom one.
  - **Chord**: every note also plays up to six more: **Shift 1-6** (-36..+36 semitones, 0 = off),
    each with an **Amount** (Mode **Velocity**: its velocity, % of the played one; **Chance**: how
    often it sounds). **Strum**: the notes start one after another, upward, Strum ms apart;
    **Tension** curves the spacing (+ faster and faster, - slower), **Crescendo** the velocities
    along it (+ louder upward). Letting go ends all of the key's notes (strummed ones still to come
    too). **Glide** (Off / Legato: while the last chord still sounds / Always): each new chord slides
    from the one before, every note from a note of it (**Pairing**: By position, lowest to lowest and
    top to top, or Nearest), **Glide time** ms or **Glide sync** (1/32 .. 1 bar); a note both chords
    share keeps sounding; notes within 30 ms count as one chord (with all shifts at 0 it glides the
    chords you play). Synths that glide per voice slide (HexWave, Mono, Acid, Oldtimer, Effect,
    SoundFont). Presets: triads, 7ths, sus, power, octaves, strummed guitar, harp roll, wide pad,
    liquid chords, future bass slide, glide only.
  - **Tracker**: one tracker column (1-64 rows) in the spirit of the Amiga trackers, MIDI only,
    started like Pattern: a key plays it from row 00, another key restarts it, letting go stops it
    (**Latch**: runs on), **Loop** (else once). **Mode** Transpose: the key moves it (C-4 plays as
    written); Fixed: as written. Each row: **NOTE** (C-4, `===` note off, `---` the note goes on),
    **VOL** (00-40 hex = velocity; empty: Velocity), **FX** (hex): `0xy` arpeggio (note, +x, +y a
    tick each), `1xx` / `2xx` slide up / down (xx/16 semitone a tick), `3xx` slide to the row's
    note (no new attack), `4xy` vibrato (speed x, depth y/8 st), `Bxx` jump to row, `Cxx`
    velocity, `Dxx` restart at row, `Fxx` speed, `E1x` / `E2x` fine slides, `E6x` loop (E60 start),
    `E9x` retrigger every x ticks, `ECx` note off after x ticks, `EDx` note delay. A tick is 1/24
    beat at the song tempo; **SPEED** ticks a row (6 = four rows a beat). Pitch effects bend the
    channel (note effects can now send pitch bend, +-24 semitones; Oldtimer and Dexed within their
    bend range, samplers do not bend). The column sits in its own scrolling box in the Effects
    window, the toolbar and titles stay on top; it follows the row playing. **EDIT** (or
    double-click) types with the PC keys: piano keys write notes (the Keyboard's octave, PgUp /
    PgDn), `` ` `` or 1 note off, hex digits in VOL / FX, Del clears, Ins / Backspace insert /
    delete a row, arrows (Shift: 4 rows), Tab, Home / End, Esc ends editing; Space still plays.
    Presets: chord arpeggios, slide bass, vibrato lead, stutter, pitch dive, swing, echo.
  - **Note Glide**: makes the channel monophonic and slides the pitch between notes; Time (ms) or
    Sync, Mode Legato (only overlapping notes) or Always. Releasing the newest key slides back to
    the one still held. HexWave and samples glide per voice (not FM); SoundFont channels glide with the
    pitch wheel (up to +-24 semitones, larger jumps start the new note without a slide)
  - **Velocity**: remaps velocities. Incoming velocities in **Lowest** .. Lowest + **Range** go onto
    **Out Low** .. **Out Hi** through a curve: **Drive** (+ most notes loud, - most notes soft) and
    **Compand** (+ toward the extremes, - toward the middle); **Random** shifts each note by up to that
    much, inside the output range. **Operation**: note-on velocity, release velocity or both. **Mode**
    for velocities outside the input range: Clip (into it), Gate (the note is dropped, with its
    note-off; the light under the curve flashes) or Fixed (every note gets Out Hi). The view draws
    the curve, Random as a grey band around it, and the input outside the range darker. With the
    defaults (1-127 in and out) nothing changes.
  - **Pitch**: transposes notes by **Pitch**: semitones (+-128; **Scale** Chromatic) or scale degrees
    (+-30; any other **Scale**, from **Root**; a note outside the scale goes to the scale note below
    first). Its view: the transposition between **-** and **+**, which step it by **Step width**
    (1-48); the wheel over it: +-1. **Lowest** / **Range**: the notes allowed out; **Mode** for the
    others: Block (dropped, the header says BLOCKED), Fold (by octaves into the range) or Limit (to
    the lowest / highest note). Changing Pitch while notes are held never leaves one hanging.
  - **Scale**: bends notes onto a scale. **Root** and **Scale** (Major, Minor, harmonic / melodic
    minor, the modes, major / minor pentatonic, blues, whole tone, diminished, Phrygian dominant;
    Chromatic changes nothing), **Snap** (a note outside the scale goes to the nearest scale note,
    or up, or down), **Transpose** (+-24 st), **Fold** (no note moves more than half an octave),
    **Lowest** / **Range** (only those notes change, the others pass). Its view is a 12 x 12 grid:
    the played note left to right, the note that plays bottom to top (from the root), notes outside
    the scale darker, the last note outlined; click or drag over cells for your own mapping (the
    scale becomes Custom). Two keys that land on one note: it ends when both are released.
  - **Note Random**: each note has a **Chance** of moving by a random step: 1 to **Choices** (1-24)
    times **Interval** (1-24 semitones). **Mode** Random (any step) or Alt (the steps in order);
    **Sign** Add (up), Sub (down) or Bi (either; in Alt mode it alternates). A note-off ends the
    note its key started, wherever it went; the effect's header shows the last move (+7, 0, -7).
    Presets: octave up sometimes, octave jumps both ways, fifths and octaves, wide random,
    alternating octave, climbing steps, subtle humanize.
  - Arpeggiator (Gate 100 %) followed by Note Glide (Legato) = a sliding, acid-style arpeggio
* **Effects per channel.** The *Effects* window (F10) always shows the selected channel.
  The left column lists the available effects (click = add after the selected one), the middle is the
  channel's chain in processing order (▲▼ move, BYP / LED = bypass, × remove, up to 8), and the right
  shows the options of the selected effect (drag or mouse wheel, Shift = fine, double-click the name =
  default). The chain runs before the channel's fader and pan. Double-click a mixer strip's header
  (number / name, or MASTER) to open its effects. Strips with effects show **FX** in the mixer.
  - **Channel 00 = master.** Step above channel 01 (↑, the CH arrows or the wheel) or click the
    MASTER strip header in the mixer: the Effects window then edits the master bus chain, which runs
    before the master fader. Notes keep playing the last instrument channel.
  - **Echo**: time (ms) or tempo sync (1/16 … 1 bar), feedback, wet level, damp (high cut on the
    repeats), ping-pong. The dry signal always passes.
  - **Filter**: low-pass, high-pass, band-pass or notch; cutoff, resonance (state-variable filter).
  - **Glitch**: step-sequenced glitches. A grid of 8 / 16 **Steps** (**Step** 1/8, 1/16, 1/32;
    on the song position while it plays, on its own clock when stopped, so live playing glitches
    too), a lane per effect, click or drag across to mark steps: **Repeat** (the step's first
    slice over and over, **Repeat size** 1/16 .. 1/128: stutters, rolls), **Reverse** (the step
    before, backwards), **Tape stop** (slows down to a stop over the marked steps in a row),
    **Gate** (chopped, **Gate rate**), **Crush** (**Crush bits**, **Crush rate**), **Pitch**
    (slices faster / slower, +-24 st; with Repeat: the repeats), **Filter** (resonant low pass,
    **Filter cutoff**). Each lane has a **Chance** % (the step fires that often: never the same
    twice). **Mix**; Clear, Random. The switches fade over a few ms (no clicks); the lanes that
    fired light up. Presets: stutter fills, bar-end tape stop, glitch hop, IDM chaos, trance gate,
    lo-fi breaks, reverse snare, pitch-up rolls, random sprinkle.
  - **Low Pass**: a high cut. **Cutoff** 40 Hz - 20 kHz (it glides: automate it for sweeps),
    **Slope** 6 / 12 / 24 / 36 / 48 dB per octave (Butterworth), **Resonance** (a peak at the
    cutoff), **Apply to** both channels, the sides only (a darker, narrower top) or the middle only.
    Presets: air cut, warm, dark, muffled (next room), underwater, lo-fi, resonant sweep.
  - **Pitch Shifter**: the audio up / down, the tempo kept: **Pitch** ±24 semitones, **Fine** ±100
    cents. **Mode** Spectral (clean on chords, pads, whole mixes; drum hits a little soft) or
    Delay-line (quick and cheap, with a warble). **Quality** Low / Normal / High: Spectral delays
    the sound 21 / 43 / 85 ms, Delay-line 10 / 20 / 40 ms (the effect's status shows it); **Mix**
    blends dry and shifted in sync (the dry part delayed as much). On the master it shifts
    everything (drums and audio clips too) and the whole song is late by the same amount. Presets:
    octave up / down, sub octave and octave up layers, fifth and major third harmonies, fourth down,
    doubler, chipmunk, monster.
  - **Noise**: the Noise Generator's noise added to the audio. **Mode** Follow: the noise follows
    the input's loudness (**Attack** / **Release**: how fast), so it sounds with the channel and goes
    quiet with it (air on a snare, breath on a vocal, grit); Always: a steady bed at **Level** (vinyl
    crackle, tape hiss, rain, wind; works on the master too); Duck: that bed dips while the input is
    above **Threshold** and comes back in the gaps; Gate: noise only while the input is above
    Threshold (a burst on every hit); Duck / Gate fade over Attack / Release. The instrument's 13 **Type**s with
    Density, Speed, Resonance, Width, low pass (Cutoff, Filter reso), High pass; **Pitch**: the note
    of Digital and Pitched. Presets: snare air, vocal breath, grit, bitcrushed hash, vinyl crackle,
    tape hiss, rain, wind, ocean, brown rumble, breathing hiss and rain in the gaps (duck), noise
    burst and crackle hits (gate).
  - **High Pass**: a low cut. **Cutoff** 10 Hz - 5 kHz (it glides: automate it for sweeps),
    **Slope** 6 / 12 / 24 / 36 / 48 dB/oct (Butterworth: -3 dB at the cutoff), **Resonance** (a peak
    at the cutoff), **Apply to** both channels, the sides only (the lows below the cutoff become mono:
    "mono bass") or the middle only. Presets: rumble cut, clean low end, leads and vocals, thin out,
    telephone, mono bass, resonant sweep, gentle 6 dB.
  - **Reverb**: size, damp, width, pre-delay, wet, dry (Freeverb).
  - **Convolution**: the channel played through the echo of a real (or any) space: every sample of
    the input starts a copy of an impulse response (IR). **Source**: Sample file (**LOAD SAMPLE** in
    the effect: any WAV / FLAC / Ogg, mono or stereo, up to 8 s: a recorded room or hall, a speaker cabinet,
    or any sound at all for creative smears: a drum hit, a vocal, a pad), or a built-in Small room,
    Medium room, Large hall, Plate, Cathedral, Cabinet, Telephone. The IR's shape is drawn with its
    name and length. **Mix**, **Gain** (IRs are evened out to the same loudness), **Pre-delay**,
    **Length** (the IR cut shorter, the end faded), **Low cut** / **High cut** on the wet, **Width**,
    **Reverse** (the IR backwards: swelling, sucked-in tails). No delay (the IR's first 512 samples
    run directly, the rest in FFT blocks); a 3 s IR costs a few % of one CPU core. The sample's path
    is saved with the song (relative to the program folder when inside it) and in effect presets.
  - **Shimmer**: a lush hall reverb with a pitch shifter inside its feedback, so on every pass
    the tail climbs another **Pitch** step (+12 octave, +7 fifth, +5 fourth, +24, +19, or -12 for
    a darkening descent): an angelic, rising wash behind pads, guitars and vocals. **Shimmer**
    sets how much pitched sound goes back in (0 = a plain hall), **Decay** 0.3-30 s, **Size**,
    **Tone** (darkens the tail), **Low cut** (keeps mud out of the pitched path), **Pre-delay**,
    **Mod** (chorus-like movement in the tail), **Width**, **Mix**. The tail always dies away,
    even at Shimmer 100% with a 30 s Decay. Presets: classic shimmer, heavenly pad, subtle
    sparkle, fifths cathedral, infinite ascent, dark descent, plain hall.
  - **Compressor**: threshold, ratio, attack, release, knee, makeup, mix (parallel compression),
    **Sidechain** (Off or one of the song's Sidechain effects by ID); shows the gain reduction.
  - **Transient Shaper**: the punch and the tail of every hit made louder or quieter, with no
    threshold (it follows the shape of the sound, not its level: quiet hits are shaped like loud
    ones). **Attack** +-100% (up to about +-10 dB on the first milliseconds: snappy or soft),
    **Sustain** +-100% (up to about +-15 dB on the ring and room: roomy or dry), **Speed** (how
    long counts as the attack: tight = a click, loose = the whole body), **Output**, **Clip** (a
    soft limit near 0 dBFS so an attack boost cannot overload; it only acts while the shaper adds
    level), **Mix**. At 0 / 0 the sound passes unchanged. Presets: punchy kick, snappy snare, tight
    drums, roomy drums, soft pluck, de-click, parallel smack, dry hits. No delay.
  - **Multiband Compressor**: the sound split into four bands (Low, Low-mid, High-mid, High) at three
    crossovers (phase-matched Linkwitz-Riley filters: with nothing compressed the bands add back up
    exactly flat), each band its own compressor: **Threshold**, **Ratio**, **Attack**, **Release**,
    **Gain** (makeup), **Solo**, **Bypass**. Global: **Knee**, **Detect** Peak / RMS, the two sides
    linked, **Input**, **Output**, **Mix** (parallel compression; the dry part goes through the same
    crossovers, so no phasing). The view: per band its level, threshold (yellow: drag up / down to
    set it, Shift fine, double-click default), gain reduction (red) with its value, its frequency
    range and S / B boxes (solo / bypass). Presets: gentle glue, mastering, tame the lows, de-ess,
    vocal control, drum punch, heavy squash, parallel crush, bright air. No delay.
  - **Squash**: three-band upward + downward compressor (the "OTT" style of processing). Phase-
    coherent Linkwitz-Riley crossovers (Low / mid, Mid / high) split the signal; in each band the
    level above -24 dB is pushed down (Downward %) and the level below -42 dB lifted up (Upward %,
    at most +24 dB, nothing below -80 dB). Depth mixes with the dry signal, Time scales attack /
    release, In / Out Gain and a gain per band. The view shows each band's level against the lift
    (blue) and squash (red) zones and where the output lands. On the master keep Depth low
    (10-30 %); it is strongest on single sounds and buses.
  - **Graphic EQ**: 10 bands (31 Hz - 16 kHz, octave peaking filters), +-12 dB each, and an
    Output gain. Drag a band's knob (red while dragged) or click on its track, wheel for 0.5 dB
    steps (near 0 it snaps to 0), double-click resets the band.
  - **Binaural Room**: hear two loudspeakers in a room over headphones. Each path from a speaker
    to an ear (the direct sound and six first reflections from walls, floor and ceiling) gets the
    interaural delay and head shadow of a spherical head model (Brown-Duda) for its direction; a
    feedback delay network adds the late reverb. Speaker angle and distance, room size, reverb
    time (wall absorption by Sabine), room level, head size, speaker voicing (flat, monitor, small,
    laptop, TV, near-field small / large, mid-range cube, bookshelf, HiFi), mode (both, left only,
    right only, mono check, next door, swap L/R, L-R side check), mix. **Cue strength** scales the
    level cues (head shadow and ears) from plain speaker crosstalk to full; **Ear cues** add the
    outer ear's notch (about 6 kHz from below to 10 kHz from above, lower for a bigger **Ear
    size**) and less highs from behind; **Time cues** switches the interaural delays. **Presets**:
    anechoic, crosstalk only (with or without time cues), small / studio / large rooms near and
    far, next door, mono and side checks, mid-range cube, laptop, flatscreen TV, HiFi living room.
    Songs from before the ear cues keep their sound (ear cues off). Put it last on the master while
    mixing on headphones, and switch it off for the export.
  - **Sample Reducer**: a remake of TbT's "Sample Reducer" (2003) from its compiled code. Sample
    rate knob (rate = knob² x the host rate, gliding to a new setting) and 7 modes: 1 smooth (the
    reduced samples joined by a 4-point Hermite curve), 2 hold (sample and hold), 3 / 4 / 5 bit
    modes (the curve read at the lowest bit of the sample count, its cube or square: glitchy
    noise), 6 / 7 a short comb tied to the rate knob (feedback, or negative); Mix (dry / wet). The
    header shows the current rate in Hz. Presets: off, telephone smooth, lo-fi hold 11 kHz, crunchy 4 kHz, glitch
    bits, cube grit, comb echo, comb negative.
  - **Preamp Warmth**: soft tube-style saturation (the Guitar Chorus's preamp on its own). Drive
    rounds off loud peaks and lifts quiet parts while loud input keeps its level; Bias tilts the
    curve for even harmonics (the warm "tube" side); Tone is a gentle high cut; Mix for parallel
    saturation; Output. Runs 2x oversampled (no audible aliasing). Presets: warm, clean glow,
    tube push, tape soft, crunch, parallel thick.
  - **Green Overdrive**: the classic green mid-hump overdrive pedal, from its published circuit.
    The clipping stage boosts only above ~720 Hz (bass stays tight and clean, the mids push
    forward) by +21 to +41 dB, two diodes clip that boost softly and symmetrically, and the clean
    input is added back (the attack stays). Drive (also rolls off the top as it rises), Tone (a
    723 Hz low-pass with the highs brought back), Level (0 dB = about bypass loudness at Drive
    50), Model 808 / 9 (the 9 slightly brighter and louder), Mix. The clipping runs 4x oversampled.
    Presets: classic, edge of breakup, lead boost, thick lead, max drive, dark blues, bright 9.
  - **Guitar Reverb**: the spring reverb of a late-60s American twin-speaker amp (1969 silverface
    Twin Reverb): a tube-driven long-decay two-spring tank (type 4AB3C1B) added to the dry signal
    by one Reverb knob (0-10; at 3 the reverb sits ~14 dB under the guitar, at 10 about level).
    Each spring is a feedback loop with a chain of stretched all-pass filters for the spring's
    dispersion: every echo is a falling chirp (the lows ~20 ms after the highs: the "drip"),
    band-limited like a tank. Dwell drives the tank (the amp's fixed drive is the default; more
    saturates and splashes); Decay (RT60, 2.9 s = the long tank), Tone and Stereo (0 = mono, as
    the amp) are extras. Presets: amp at 3 / 5, surf, subtle space, dark tank, wide springs, drippy.
  - **Guitar Phaser**: the 1970s six-stage phase shifter (Oberheim's design, sold as the Maestro
    PS-1 / PS-1A): six all-pass stages on matched JFETs swept by a triangle LFO (the JFET curve
    lingers at the low end), mixed 50 / 50 with the dry signal: three notches sweeping from the
    bass to ~7 kHz. Speed is the original's three buttons (Slow / Medium / Fast), whose changes
    ramp (Ramp time); the three rates are adjustable (estimates: 0.25 / 1.2 / 5.5 Hz). Extras with
    the original as their default: Depth, Feedback (+ jet / - hollow), Mix (100 % = vibrato),
    Stereo phase. Presets: medium / slow / fast (original), vibrato, jet, hollow, subtle, wide.
  - **Yellow Overdrive**: the classic yellow overdrive pedal (1981), the green overdrive's circuit
    family with its own character: more drive (+18 to +47 dB above ~720 Hz), a top roll-off that
    deepens with the drive (down to ~1.56 kHz: smoother at full drive), and asymmetric clipping
    (two diodes one way, one the other: even harmonics, a grittier edge). Level (0 dB = about
    bypass at Drive 50; nearly clean at Drive 0), Tone (720 Hz low-pass with the treble brought
    back; an approximation of the original network), Drive, Mix. 4x oversampled. Presets:
    classic, clean boost, blues, rock rhythm, smooth lead, into a hot amp, warm & dark.
  - **Orange Distortion**: the classic orange hard-clipping distortion pedal (1978), from its
    published circuit: a transistor booster (~+35 dB), an op-amp stage with gain 1 + Dist / 4.7 k
    above ~72 Hz, a 7.2 kHz low-pass into two silicon diodes to ground (hard clipping), and the
    Tone blend of a 234 Hz low-pass and a ~1.06 kHz high-pass (the mid scoop around 500 Hz at
    noon). Tone, Level (0 dB = about bypass loudness), Dist, Mix. 4x oversampled. Presets:
    classic, crunch, hard rock, full distortion, scooped metal, bright lead, dark fuzz.
  - **Wah Wah**: a dynamic wah like the classic digital touch-wah pedals. A resonant wah filter
    (~300 Hz - 2.5 kHz; with Bass ~100 Hz - 1.2 kHz) swept by the playing: **Up** / **Down** (the
    picking strength, Sens, opens it from the Manual position up or down, falling back at the
    Decay speed), **Sharp** (much more resonance: synth-like), **Humanizer** (two formant filters
    morphing from Vowel 1 to Vowel 2: talking "ya-ya" / "wow"), **Tempo** (auto-wah around Manual
    at a note Rate of the song tempo, on the beat while playing) and **Pedal** (Manual is the
    treadle: automate it). Mix, Level (about bypass loudness per mode at 0 dB). Presets.
  - **Curve Gate**: the volume follows a curve you draw, looping in time with the song: trance
    gates, stutters, sidechain-style pumping without a sidechain. In its view drag a point (snaps
    to 1/32 of the cycle; Shift: free), click empty space to add one (up to 32), right-click to
    delete, wheel over a segment to bend it, double-click a point to straighten its segment; a dot
    shows where the curve is. **Speed** 1/16 .. 4 bars (or Free with **Rate**), **Depth**,
    **Smooth** (no clicks at hard steps), **Offset** (shift in time), **Mix**. Shapes in the Preset
    menu: pumps (1/4, 1/8, hard, soft), gates 1/8 and 1/16, three trance gates, stutter, ramps,
    triangle, slow swell. While the song plays the curve follows the song position.
  - **Limiter**: a lookahead brickwall limiter for the master (or any channel / bus). **Threshold**
    (the arrow in its view: drag it; limiting starts where the input crosses it), **Output** (the
    ceiling: drag its arrow), **Maximize** (on: the input is raised by Output - Threshold, so
    lowering the Threshold makes it louder while the peaks stay at Output; off: the peaks are held
    at the lower of the two), **Release** or **Auto release** (fast for short peaks, slower the
    longer it limits), **Lookahead** 1.5 / 3 / 6 ms (the gain is fully down before each peak; this
    is also its latency), **Mode** Standard / Soft Clip (rounds the peaks in: warmer, louder) /
    True Peak (also holds the peaks between samples, 4x oversampled detection), **Link** (how much
    the two sides share the gain reduction), **Routing** L/R or M/S. The view shows Input, the
    orange gain-reduction meter with its value, and Output; double-click a meter: its default.
    Presets: master -0.3 dB, loud master, gentle soft clip, true peak -1 dBTP, drum bus, safety only, wide M/S.
  - **Guitar Delay**: a pedal-style stereo delay built from the DSP of QDelay (tilr, GPL-3).
    **Mode** Normal / Ping-pong (mono in, the repeats bounce between the sides) / Reverse (each
    stretch of **Time** played backwards, then repeated). **Time** 20 ms-2 s or **Sync** to the
    tempo (the header shows the real time); changes glide like tape. **Feedback** up to 110 %
    (over 100 % the repeats grow into oscillation, held by the loop clamp; PANIC clears it), **Low cut** / **High cut** shape every
    repeat, **Mod depth** / **Mod rate** chorus the repeats, **Tape** adds wow & flutter (ChowDSP's
    model), **Saturation** puts QDelay's TapeHead saturation in the feedback loop (repeats get
    dirtier as they fade; scaled to unity gain, so it never lengthens the repeats), **Duck** lowers the echoes while you play. **Mix** keeps the dry signal
    at full level up to 50 %, then fades it (QDelay's law); **Level** is the output.
    Presets: Slapback, Dotted eighth lead, Analog warm, Tape echo, Ping-pong quarters, Reverse
    swell, Ambient wash, Ducked lead, Lo-fi dub, Runaway oscillation.
  - **Wow & Flutter**: the tape pitch wobble of the Guitar Delay on its own (ChowDSP's model via
    QDelay). **Wow** is a slow sway (depth, rate, drift = rate wander, variance = random wander),
    **Flutter** a fast capstan wobble (depth, rate); depth sets the pitch swing at any rate (100 %
    wow ~ +-110 cents, 100 % flutter ~ +-40 cents), **Amount** scales both, **Mix** below 100 %
    blends the steady signal back for a tape chorus. Latency 7 ms. Presets: Gentle tape, Worn
    cassette, Warped record, Old reel-to-reel, Fast flutter, Seasick, Tape chorus.
  - **Spectral Bender**: bends a sound between pure tones and pure noise in the frequency domain
    (after the idea of Anarchy Sound Software's Convoluter; our own implementation). Each frame's
    spectrum (2048-point FFT, 1024 bands, 4x overlap) is convolved with a bell-shaped kernel
    **Width** bands wide (the "spectral convolution matrix", drawn in the window). **Depth** +
    blends toward the smoothed spectrum and scrambles the phases (pure noise at +100 %); Depth -
    keeps what stands above it (pure tones at -100 %). Each frame keeps its loudness; Mix (the dry
    signal delayed to match). Latency 2048 samples (~43 ms at 48 kHz). Presets.
  - **Spectral effects** (one shared spectral engine: overlapping FFT blocks; **Quality** Low / Normal
    / High = a block of 1024 / 2048 / 4096 samples, the sound 21 / 43 / 85 ms late; **Mix** keeps
    dry and wet in sync):
    - **Spectral Freeze**: **Freeze** on holds the sound of that moment for ever (a drone or pad
      from any chord, voice or hit; automate it), faded in / out over **Fade**; **Blur** lets each
      frequency wander a little (a living drone).
    - **Spectral Smear**: every frequency's level drags out over **Time** (rises follow **Attack**):
      a ghostly wash, half reverb, half dream.
    - **Spectral Robot**: the robot voice: anything at one buzzing pitch (**Voice** High 188 / Mid
      94 / Low 47 Hz), words and timbre kept.
    - **Spectral Whisper**: the phases scrambled (**Amount**): breathy noise in the sound's own
      shape: a whispered voice, a ghost synth; the level kept.
    - **Spectral Gate**: keeps the frequencies within **Range** dB of the loudest (**Soft** knee):
      thin, whistly, underwater, or the hiss taken out; **Invert** keeps only the quiet part (noise,
      breath, room).
  - **Frequency Shifter**: every frequency moved by **Shift** Hz (+ **Fine**), not by an interval:
    small shifts phase and beat, big ones turn metallic and bell-like (single-sideband: a Hilbert
    allpass pair); **Feedback** spirals (the endless rising / falling "barber pole"), **Spread**
    shifts the right side the other way (wide, swirling), **Mix**. **Direction**: Up, Down (the
    shift reversed), or Both (ring mod): the up and the down copy together and the original gone,
    the classic ring modulator (robot voices at ~30 Hz, clangy bells at a few hundred Hz, tremolo
    under ~10 Hz). No delay.
  - **Ring Modulator**: the sound multiplied by a **Carrier** wave (Sine, Triangle, Square or Saw):
    every frequency becomes its sum and difference with the carrier and the original is gone (robot
    voices, clangy bells, sci-fi metal; the square / saw carriers give the rough sound of old analog
    ring modulators). **Mode** Fixed Hz (**Frequency**) or Follow note: the carrier is the note the
    channel plays moved by **Interval** semitones, so the bells stay in tune across the keyboard
    (with chords: the newest held note), **Glide** between notes. **Fine** (cents), **LFO rate** /
    **LFO depth** sweep the carrier (up to +-2 octaves: warbling), **Amount** blends back to the
    original (amplitude modulation, same loudness), **Stereo** offsets the right carrier's phase,
    **Mix**. Presets: robot voice, clangy bells, tuned bells (fifth), tuned metal (tritone), octave
    grit, analog square, sci-fi warble, slow sweep, tremolo, saw buzz. No delay.
  - **Guitar Chorus**: a 1960s photocell "vibe" pedal. A lamp driven by a slow oscillator lights
    four photocells that set four phase-shift stages, each with its own capacitor (15 nF, 220 nF,
    470 pF, 4.7 nF), so the notches sweep unevenly from the bass to the treble; the lamp's lag and
    the cells' fast-attack, slow-release response make the sweep throb. **Chorus** (dry + phased:
    moving notches) or **Vibrato** (phased only: pitch wobble); Speed, Intensity, Lamp (how lazy
    the throb is), Drive (preamp), Stereo phase (the original is mono), Mix, Volume; presets
    (classic, slow swirl, fast throb, vibrato, wide stereo, driven, subtle shimmer).
  - **Stereoscope**: passes the audio unchanged and shows the stereo field (nanovg):
    **Goniometer** (Lissajous: mono is vertical, wide spreads out, out of phase lies flat),
    **Polar** (each sample at its stereo angle and level; red = out of phase) or **Panorama**
    (per frequency band from 30 Hz to 16 kHz: pan position, level as dot size, phase as colour,
    spread as line length), with correlation and balance bars. The header shows correlation,
    width (side share) and balance. **Solo** mid / side / left / right lets you listen to one part
    (as mono; turn it off again!). Auto gain or zoom, persistence (trace afterglow).
  - **Sidechain**: an FL-style peak controller. Put it on the trigger (e.g. the kick); it follows
    the level and publishes a control value under its ID, shown as "Sidechain #N": Base + Volume x
    envelope (Invert: Base - Volume x envelope). Peaks are instant; Decay sets the fall and Tension
    its curve. Mute silences its output (ghost trigger). A Compressor whose Sidechain dropdown picks
    #N uses that value as its detector: classic sidechain pumping, e.g. threshold -30 dB, ratio 8,
    attack 1 ms, release 150 ms on the bass, keyed by the kick. A removed or bypassed Sidechain
    switches the compressor back to its own input ("sidechain not found").
  - **Waveshaper**: distortion by a curve you draw: every sample's level (IN, along the bottom)
    becomes the curve's value (OUT, up the side). The straight diagonal changes nothing; an S bend
    saturates softly, a flat top clips, folds and stairs fold and crush. Drag a point (snaps to a
    1/32 grid; Shift: free), click to add one, right-click to delete, the wheel over a segment bends
    it, double-click a point straightens its segment; the two end points move only up / down. A
    yellow line shows how far the sound reaches on the curve. **Mode** Unipolar (draw the positive
    half, the negative is its mirror: odd harmonics, tube / tape-like) or Bipolar (the curve spans
    -1..+1, the halves can differ: even harmonics too, warmer). **Pre** (drive), **Post**, **Mix**,
    **Oversample** Off / 2x / 4x (much less aliasing; 16 samples of delay, the dry part delayed to
    match), **Center** (removes the DC an uneven curve leaves). Presets: clean, soft saturation,
    warm tape, hard clip, tube (uneven), fuzz, foldback, bit steps, rectifier (octave up), half-wave,
    gentle edge.
  - **Distortion**: soft / hard clip, fuzz, wavefold; drive, tone, output, mix.
  - **Chorus**: 1-3 voices on sine LFOs; rate, depth, delay, width (stereo spread), mix.
  - **Flanger**: swept short delay with feedback (negative = hollow); rate or tempo sync
    (1/4 … 4 bars), depth, delay, stereo (LFO offset left/right), mix.
  - **Vibrato**: pitch vibrato with depth in cents (kept the same at any rate); rate or tempo sync
    (1/16 … 1 bar); shape: sine, triangle (two alternating pitches, trill-like), square (pitch
    blips), saw up/down (steady detune, the wrap is crossfaded), random (drift); smooth (rounds
    the shape); stereo (LFO offset); channels: stereo, mid only or side only; mix (lower = chorus).
  - **Stereo Expander**: mid/side widener that only changes the side signal, so the mono sum stays
    the same (mono-compatible). Width 0-200 % (0 = mono), Expand + Delay (adds a delayed copy of the
    mid to the side: widens even mono sources), Bass mono (keeps the side out below 20-500 Hz),
    Auto gain (keeps the loudness). The header shows the stereo correlation (+1 mono, 0 wide,
    negative = phase problems in mono).
  - **Mono**: the chain from here on in mono: both sides become (L + R) / 2. No settings.
  - **Notepad**: a text area for your own notes (ideas, settings, lyrics, to-dos) in any effect
    chain, the master's too. The sound passes unchanged. The text is saved with the song and in
    effect presets; while you type in it, keys type instead of playing notes or triggering shortcuts.
  - **Analyzer**: passes the audio unchanged and shows it, drawn with nanovg: **Spectrum** (log
    frequency, filled curve, peak hold; click to reset) or **Sonogram** (scrolling time x frequency).
    Source mid / side / left / right / left + right, FFT size 1024-8192, smoothing (1/12-1/3 oct),
    slope (0-6 dB/oct tilt so a typical mix looks flat), speed, range. The header shows momentary
    and short-term loudness (ITU-R BS.1770 / EBU R128 LUFS) and the sample peak. Put it last on a
    channel or on the master.
  - **Voice Changer**: pitch and formant of a voice, separately (pitch-synchronous overlap-add:
    the voice's pitch period is found, grains of two periods are laid down again at the new spacing).
    **Pitch** (+-12 st: the formants stay, no chipmunk), **Formant** (+-12 st: - bigger / male, +
    smaller / female, the pitch stays), **Robotic** (a monotone robot; Pitch sets its note), **Mix**
    (the dry part is delayed as much as the effect: ~43 ms). The header shows the voice's pitch.
    Presets: male -> female, female -> male, deep, monster, chipmunk, child, robot...
  - **Vocoder**: goes on the **voice** channel (the modulator: a vocal sample, an Audio Clip, any
    sound); **Carrier** picks an instrument channel (e.g. HexWave or Oldtimer playing chords). The
    vocoder hears the carrier after its effects but before its fader and mute: **mute the carrier
    channel** to hear only the vocoded sound. A bank of **Bands** (8 / 12 / 16 / 24 / 32, **Low** ..
    **High**) measures the voice in each band (**Attack**, **Release**) and shapes the carrier's same
    band. **Formant** shifts the carrier's bands (+ smaller, - bigger: chipmunk / monster), **Width**
    (narrow, resonant .. wide), **Sibilance** (the voice's s / t / f let noise through, so words stay
    clear), **Tilt** (highs up / down). Mixer: **Vocoded**, **Carrier mix**, **Voice mix**; **Input
    flip** swaps the roles. No carrier picked: the voice passes unchanged. Presets
  - **Tempo Delay**: a stereo delay timed in **steps** of a note value (Step 1/4 .. 1/32; Time L / R
    0.25 .. 32 steps, e.g. 6 x 1/16), at the song tempo or its own (Sync, Tempo); **Offset** L / R
    (+-8 steps) shifts each side. **Feedback** L / R and **Cross feed** (ping-pong). Inside the loop
    (every repeat again): a **Filter** per side (HP / BP / LP, freq, reso), **High cut** and **Low
    cut** (1 or 2 poles). **Ducker** (the echoes duck while the input plays: Range, Speed), **Gate**
    (echoes under Threshold close: Speed). Mixer: **Delay L / Delay R / Dry** levels, each on / off.
    The **link** switches make the right side follow the left (feedback, filter, delay level). Presets
  - **Oscilloscope**: passes the audio unchanged and draws the waveform (nanovg). Sync **Pitch**
    detects the note (YIN) and shows 1-8 whole cycles from the same point of the cycle, so a held
    note stands still; **Trigger** shows a fixed time (1-500 ms) from a rising zero crossing;
    **Free** shows the latest samples. Source mid / side / left / right / left + right, auto gain
    or zoom, freeze. The header shows the detected pitch, e.g. `220.0 Hz A3 +2 ct`.
* **Play with MIDI notes.**
  - MIDI input uses the ALSA sequencer. It connects to every MIDI source by itself, including
    devices you plug in later.
  - `Follow` mode: all MIDI input plays the selected channel.
  - `Multi` mode: MIDI channel N plays rack channel N (so only channels 1-16 are reachable this way).
    Program change and bank select (CC0) work.
  - You can also play with the computer keyboard (`Z S X D C…` / `Q 2 W 3 E…`, PgUp/PgDn changes
    the octave) or by clicking the on-screen keyboard. **Auto-switch** (Keyboard window, on by
    default): the keys play the selected channel; off: a dropdown picks the instrument they play
    (PC keys, the on-screen keys and MIDI in Follow mode) while you select and edit other channels.
  - **MIDI recorder** (Keyboard window toolbar): **Len** (beats, wheel), **●** records what you play
    on the keyboard's channel (PC keys, on-screen keys, MIDI) for Len beats while the metronome
    clicks, **▶ / ■** plays it back (through the channel's note effects; it shows on the keys),
    **Clear** empties it, and the **file icon** is dragged onto the piano roll: the recording becomes
    notes in the pattern there (at the beat you drop it, on the grid; the pattern grows if needed).
    Its ☰ menu: **Start on the first note** (else at once), **Play after recording**, **Loop
    playback** (else once), **Overdub** (● while it plays adds to it), and Hold (sustain pedal).
    The recording is not saved: drag it to a pattern to keep it.
  - **Play history** (Keyboard window ☰ > **Dump play history to piano roll...**): every live note
    (all channels) is kept all the time, no recording needed. The dialog asks how many minutes back
    (1-120); those notes go into the current pattern after its notes (an empty pattern: from beat 0),
    timed at the tempo, the first note on a bar. Silences longer than 2 bars are shortened to 1 bar
    (by whole bars, the beats stay on the grid). Remote: `history_dump <minutes>`. Settings > PC keys > Alternative plays the
    keys as semitones in order, row by row: `Z X C V B N M , . /`, then `A S D F G H J K L ;`,
    `Q W E R T Y U I O P`, `1 2 3 4 5 6 7 8 9 0` (40 notes; keys by position: on QWERTZ it starts at `Y`).
    **Blues** uses the same keys, each the next note of the C blues scale (C Eb F F# G Bb, from
    the Keyboard's octave up): no wrong notes. **Reverse** (next to it) plays any layout's notes in reverse order: the same range, the top
    note on `Z`, going down to the right.
* **Mixer out per channel.** Each channel renders on its own TinySoundFont instance (they share
  the sample data) and goes through its own strip: fader, pan, mute, solo and a stereo post-fader
  meter. Middle-click a channel's name in the Mixer to open its Instrument window. The strips feed the master bus, which goes to ALSA.
* **Master Pitch.** The master strip's knob: every instrument up / down to an octave (±1200
  cents), the tempo kept: drag (Shift = fine, whole cents), wheel = a semitone, double-click = 0.
  Synths and SoundFonts follow by their pitch bend, FM (Dexed) by its master tune, the Sampler,
  Drum Sampler and Slicer play their samples faster / slower; Audio Clips stay as they are (their
  length on the playlist). Saved with the song. Remote: `mixer 0 pitch=<semitones>`.
* **Send buses.** The ☰ menu of the Mixer: **Create Send Bus** (up to 4) / **Remove Send Bus**
  (the last one). A bus strip sits on the right next to the master, with pan, mute, fader and its
  own effect chain (click its name to select it, double-click for the Effects window): e.g. one
  reverb for several channels. Every channel strip has a **SEND** row per bus, stacked in bus
  order (number on the right): the green bar is the send level to that bus (drag, wheel,
  double-click = 0). **PRE** (next to SEND) makes the channel's sends pre-fader: they are taken
  after its effects but before its fader, pan and mute, so muting or pulling down the dry channel
  leaves the reverb / delay on the bus playing (a solo on another channel still silences them).
  Off (default): post-fader, the sends follow the fader, pan and mute.

* **Playlist + piano roll (MIDI sequencer).**
  - A pattern is MIDI for one rack channel. Clips of patterns go on the playlist tracks; a pattern
    loops inside a longer clip.
  - The piano roll is polyphonic and has a velocity lane. Its toolbar has pattern clone and delete,
    a channel picker, snap (straight and triplet), pattern length in bars, and quantize.
  - **Quantize window** (piano roll ☰ menu > Tools > Quantize…): **Grid** (1/1-1/64, triplets
    1/6-1/48, dotted 1/8 and 1/16, or the piano roll's snap); **Start** on / off with **Start
    strength** (100 % = exact, less keeps some human feel) and **Sensitivity** (only notes this close
    to a grid line move); **End**: keep the length, snap the end to the grid, or length = one grid
    step, with **End strength**; **Swing** (every second grid position later, 100 % = triplet
    shuffle); **Scale** quantization (14 scales, root, nearest / up / down). **Apply** works on the
    selected notes, or on all notes of the pattern; **Undo** puts back the notes from before the
    last Apply. The toolbar's Quant button (Ctrl+Q) still snaps to the piano roll's snap at once.
  - **Grooves** (piano roll toolbar: **Groove** and ⋯; ☰ menu > Tools > Groove…): a pattern plays
    with a feel, its notes unchanged. A groove is steps on a grid, each a timing offset (earlier or
    later) and an accent; the time between two steps is warped in proportion, so straight 16ths
    follow an 8th swing. 24 grooves in `presets/groove` (Swing 16 at 52-66 %, Swing 8 at 54-66 %,
    Triplet Shuffle, Lazy Backbeat, Pushed Hats, Laid Back, Head Nod, House Shuffle, Drunk Drummer,
    Rushing, Samba 16, Accents 4 / 8); drag one from the browser onto the piano roll, or pick it in
    the toolbar. The **Groove window**: **Base** (the grid its steps sit on, 1/4-1/32, triplets),
    **Quantize** (the notes pulled to the grid first), **Timing**, **Random** (up to a quarter step,
    different on every loop), **Velocity** (how much of its accents), and the song's **Global
    amount** (0-130 %, every pattern). **Extract** (also in the ☰ menu) makes a groove from the
    pattern's notes and saves it for other patterns; **From MIDI…** makes one from a MIDI file (a
    played drum loop) and uses it; **Commit** (☰ menu: Commit groove) writes the groove into the
    notes and turns it off (Ctrl+Z undoes it). The song keeps each pattern's groove (it plays on
    another computer without the file). Remote: `groove <pattern> "Swing 16 58" base=1/8
    timing=80`, `groove <pattern> extract|commit|none`, `groove <pattern> midi=/path.mid`,
    `grooves`, `grooveamount 110`.
  - **Patt / Song** (one button, click to switch): Patt loops the current pattern, Song plays the playlist.
  - **Automation** (toolbar curve button, or right-click a parameter's name in the Effects /
    Instrument window, or a Mixer fader / pan knob): a lane moves one parameter over the song in
    Song mode: a channel's volume, pan or sends, the master / a bus volume, any effect parameter,
    any synth parameter (Mono, Effect, HexWave, FM, SoundFont envelope, Slicer). In the
    Automation window pick the lane (or **Add** one for the selected channel), click to add points
    (snapped to the playlist snap; Shift: free), drag them, right-click to delete; wheel scrolls,
    Ctrl+wheel zooms; the value under the mouse is shown in the parameter's units. Points are
    joined by straight lines on the parameter's own scale (a cutoff sweeps in octaves). The
    engine applies the lanes every audio block while the song plays; stopped, the knobs are yours.
    **On** switches a lane off; lanes are saved with the song. The window has a horizontal
    scrollbar; its ☰ menu > **Nest in playlist** also shows every lane as a row below the
    playlist's tracks (same zoom and scroll as the clips; edit points there the same way). The
    AUTOMATION header folds the section; a lane's header has an on / off LED; click its name to
    open it in the window for finer editing. The setting is remembered. An effect lane remembers the effect's
    type, so reordering the chain never moves the wrong effect.
  - **Song loop**: the playlist ruler shows the loop as a lit band with a handle at each end. By
    default it runs from the start to the end of the last clip (whole bars, at least 4); drag a
    handle (snapped) to loop just a section: playback runs into it and then repeats it.
    Right-click the ruler for the automatic loop again. Saved with the song.
  - **Metronome** (toolbar, next to Record): a click on every beat while playing, higher on the
    first beat of each 4/4 bar (and where a pattern loop starts again). It is added after the
    master fader and effects, so it never goes through them; remembered between runs.
  - The sequencer runs in the audio thread. You can edit while it plays without cutting notes.
  - **Record** (Ctrl+R) writes what you play (MIDI keyboard, PC keys or on-screen keys) into the
    current pattern while the transport runs. Playback overdubs as it loops.

* **Song files.** The logo menu has *Open Song…*, *Save Song* (Ctrl+S) and *Save Song As…*. A `.dsong`
  file (text) holds everything: patterns, arrangement, instruments, samples, effects and mixer. They go
  to `resources/songs` by default; paths inside the project are stored relative to it.
* **Export as WAV.** *Export as WAV…* in the logo menu renders everything in the playlist, from the
  start to the end of the last clip (whatever PATT / SONG and the loop are set to), plus up to 4 s for
  reverbs and echoes to ring out (silence at the very end is left out), into a 24-bit stereo WAV at
  the audio device's rate, faster than real time (the window waits a moment). The metronome is not
  in it; the transport carries on as it was. Default: `resources/exports/<song name>.wav`.
* **Confirmations.** Destructive actions ask in a message box (Enter = the highlighted button,
  Esc = Cancel): New Song, removing a channel, deleting a pattern, opening a song over unsaved
  changes, and closing the window ("Save changes to …?" with Save / Don't save / Cancel when the
  song, channels, instruments, effects or mixer changed since it was last saved or loaded).
  Commands from the AI connector never ask.
* **AI connector (MCP).** `tools/ds-daw-mcp.py` is an MCP server (Python 3, standard library only)
  that lets Claude make music in the running DAW: set tempo and instruments, write patterns, arrange
  clips, add effects, mix and play. The project's `.mcp.json` registers it for Claude Code in this
  folder (approve it once; `/mcp` shows its status). Another client:
  `claude mcp add ds-daw -- python3 /path/to/tools/ds-daw-mcp.py`.
  - The DAW listens on a private Unix socket, `$XDG_RUNTIME_DIR/ds-daw2.sock` (mode 0600, only your
    user; override with `DSDAW_SOCKET`, disable with `--no-remote`). Commands are one text line each
    and are listed at the top of `src/Remote.cpp`; you can try them by hand:
    `echo state | socat - UNIX-CONNECT:$XDG_RUNTIME_DIR/ds-daw2.sock`
  - Edits appear live in the window and can be undone only by hand, like any edit.

The program always starts with a new, empty song (an empty rack); songs are opened and saved as
`.dsong` files (each SoundFont channel with its file and envelope; songs from before per-channel
SoundFonts load with their one SoundFont on every SoundFont channel). Preferences (default SoundFont, octave, velocity, MIDI routing,
song / pattern mode) are kept in `~/.config/ds-daw2/session.ini`.

## Languages

Settings > Interface > **Language** (it changes when Citrux starts again). The texts are in
`resources/locale/<code>.json` (and `~/Documents/citrux-files/locale/`, which wins): a flat JSON
object, the English text as the key, its translation as the value, plus `"_language"` (the name in
the list). A text a file lacks shows in English, so a file can be partial.
`resources/locale/en.json` lists every text (`python3 tools/locale_extract.py` writes it again from
the layout and the code; `--check` lists what each language file still lacks). To add a language:
copy en.json to e.g. `de.json`, set `"_language": "Deutsch"`, translate the values. Shipped:
English, Croatian (`hr.json`, the main windows, menus, settings and common parameters so far).
File, folder, sample and preset names are never translated.

## Your files

At start Citrux makes `~/Documents/citrux-files` when it is missing, with empty folders named as
in `resources/` (samples, presets, songs, soundfonts, wavetables...). Nothing is copied there: it
is the place for your own data. The browser lists your samples (`samples/`, as "my samples") and
presets (`presets/`, as "my presets") next to the shipped ones.

## Settings

The Citrux menu (the logo, top left) › **Settings...**: the audio **Output** (the ALSA playback devices;
**Rescan** after plugging one in) and **Buffer** (5-80 ms: less delay when you play, or no dropouts
on a busy computer), applied with **Apply** (the audio restarts; **Now** shows what runs); the
**MIDI** input routing (as the toolbar's switch); the interface **Scale** (75-200 %, at once);
the **Colors** of the whole interface (Hornet (the default), High contrast, Monokai, Dracula, M2000, Cactus, Nightwatch, Buzz, Gray Alien (light: Ableton-like greys), High contrast light (black and white only), Fruity (blue-slate panels, lime LEDs, orange highlights), Skale (the original colors); at once: one
color mapping applied to the stylesheet and to every drawn view);
**Ask before exit** (an unsaved song always asks); the **Tempo** of new songs; the **Metronome**
volume. They are kept in `~/.config/ds-daw2/session.ini`. **Exit** in the same menu closes the
program (it asks to save an unsaved song first).

## Keys

| Key | Action |
|---|---|
| Space | play / pause |
| Ctrl+R | record |
| Ctrl+S | save song (asks for a name the first time) |
| F5 / F6 / F7 / F4 / F9 / F10 / F3 / F2 | playlist / channel rack / piano roll / keyboard / mixer / effects / instrument / audio clips |
| F11 | fullscreen on / off (on the monitor the window is on) |
| Del, Ctrl+A, Ctrl+Q | piano roll: delete, select all, quantize |
| Ctrl+C, Ctrl+X, Ctrl+V | piano roll: copy, cut, paste the selected notes (paste: at the beat under the mouse on the grid, else where they were; into any pattern; the pasted notes are selected) |
| Ctrl+D | piano roll: duplicate the selection right after itself |
| (☰ > Trim) | piano roll: every note to the start (the first on beat 1, the spacing kept), the pattern to whole bars around them; Ctrl+Z undoes it |
| (☰ > Spread) | piano roll: the selected notes (none selected: all) stretched in time, the first one staying, so the last one ends at the end of the pattern; Ctrl+Z undoes it |
| (☰ > Adapt) | piano roll: the selected notes' (none: all) grid guessed, the notes put evenly on it, its step the largest musical value (1/32 to 2 beats, triplets, dotted) that fits them into the pattern; the lengths scale along; Ctrl+Z undoes it |
| (☰ > Save as MIDI...) | piano roll: the pattern's notes as a .mid file (format 0, the song's tempo, the pattern's channel: 10 stays GM drums); the dialog starts in presets/midi with the pattern's name |
| (☰ > Selection > Delete unselected) | piano roll: keep only the selected notes, moved to the start (the first on beat 1; the pattern shrinks to whole bars around them); needs a selection, Ctrl+Z undoes it |
| Ctrl+Z, Ctrl+Y / Ctrl+Shift+Z | piano roll: undo, redo (up to 200 steps: drawing, moving, resizing, erasing, velocity, the pattern length, delete, cut, paste, duplicate, transpose, quantize, MIDI and recorder drops; an undo in another pattern shows that pattern) |
| Ctrl+↑/↓ (+Shift) | piano roll: transpose selection by a semitone (octave) |
| F8 | browser |
| ↑ / ↓ | select channel (only channels in use; above the first is 00 = master) |
| Piano roll mouse | drag on empty = new note, drag a note = move (edge = resize), right click = delete, Ctrl+drag = box select, Ctrl+wheel = zoom, Alt+wheel = row height |
| ← / → | previous / next instrument |
| PgUp / PgDn | octave |
| Esc | panic |
| F12 | RmlUi debugger |
| Click the logo | menu: Open / Save / Save As, **New Song** (asks first: empties the song, rack, effects + mixer) |

## Layout

    src/main.cpp            window, input, main loop
    src/Remote.*            remote-control socket (commands for the MCP connector)
    tools/ds-daw-mcp.py     MCP server: tools for AI assistants -> Remote socket
    src/Song.*              song model (patterns, clips, tracks, grooves) + song file
    src/Groove.*            grooves: played with (time warp, accents), .groove files, extract, from MIDI, commit
    src/ui/GroovePanel.*    the Groove window
    src/AppState.*          UI state, session file, song -> sequence compiler
    src/audio/Engine.*      SoundFont engine, sequencer, per-channel mixer, ALSA output
    src/audio/Sampler.*     WAV loader + per-channel sampler voices
    src/audio/Effects.*     insert effect framework (parameters, registry) + Echo, Filter,
                            Reverb, Compressor, Distortion, Chorus, Flanger, Vibrato,
                            Stereo Expander, Analyzer, Oscilloscope, Stereoscope, Sidechain,
                            Squash
    src/ui/AnalyzerView.*   nanovg spectrum / sonogram display of the Analyzer (FFT on the UI thread)
    src/ui/ScopeView.*      nanovg oscilloscope display with YIN pitch sync
    src/ui/InstrumentPanel.* Instrument window (type, preset, sample, sampler options)
    src/ui/SampleView.*     nanovg sample waveform with draggable start / end
    src/ui/Dialog.*         modal message box (confirmations)
    src/ui/StereoView.*     nanovg goniometer / polar / panorama display of the Stereoscope
    src/ui/BandsView.*      nanovg band meters of Squash
    src/ui/GeqView.*        nanovg sliders of the Graphic EQ
    src/ui/SpectralView.*   nanovg convolution kernel of the Spectral Bender
    src/ui/HexWaveView.*    nanovg picture of a HexWave cycle
    src/ui/Fft.h            shared FFT for the display views
    src/audio/HexSynth.*    HexWave synth (stb_hexwave oscillators, filter, envelopes)
    src/audio/Dx7.*         DX7 .syx banks (32-voice banks and single voices)
    src/audio/DexedSynth.*  FM (Dexed): voices / controllers around Dexed's Dx7Note and engines
    src/audio/dexed_compat/ stand-ins for the Dexed parts not built (JUCE logger, tuning lib, MTS-ESP)
    src/audio/Wavetable.*   wavetables: built-ins, .wav loading, tables from any sound and drawn ones,
                            band-limited per-octave copies
    src/audio/WtSynth.*     wavetable synth (two oscillators, unison, filter, envelopes, LFO)
    src/audio/Wt2Synth.*    Wavetable 2 (three oscillators, warps, mod osc, sub / noise, two filters, three envelopes,
                            two LFOs, a stepper, a mod matrix)
    src/audio/SqueeSynth.*  Squee (three oscillators on 75 waves, 4-pole filter, four envelopes, three LFOs; .syx programs)
    src/ui/WavetableView.*  nanovg 3D frame stack of a wavetable oscillator
    src/ui/Wt2BarsView.*    Wavetable 2's drawn tables: 32 harmonic bars, start and end
    src/ui/Wt2StepsView.*   Wavetable 2's stepper: 16 drawn steps
    src/audio/MidiIn.*      ALSA sequencer MIDI input
    src/ui/                 WindowManager, BrowserPanel, RackPanel, PlaylistView, PianoRollView,
                            KeyboardView, MixerView, EffectsPanel, NvgView
    assets/ui/              main.rml, citrux.rcss
    vendor/                 RmlUi (Core+Debugger+GLFW/GL3 backends), nanovgx2, TinySoundFont, stb, stb_hexwave,
                            dexed-master (only source/msfa and source/engine are built)

## License

Citrux is free software under the GNU General Public License, version 3 ([LICENSE](LICENSE)),
because it includes Dexed's GPL-3 engines. The libraries under `vendor/` keep their own licenses
(all compatible with GPL-3): Dexed (GPL-3; its msfa engine Apache-2.0), QDelay (GPL-3; ported
in `src/audio/GuitarDelay.cpp`, with ChowDSP's wow & flutter, GPL-3), RmlUi (MIT), nanovg
(zlib), TinySoundFont and stb / stb_hexwave / stb_vorbis (MIT / public domain). The default SoundFont,
TimGM6mb (Tim Brechbill, David Bolton), is under the GNU GPL v2. The DX7 voice banks in
`resources/dx7` are from the public-domain DX7 patch collection at
[homepages.abdn.ac.uk/d.j.benson](https://homepages.abdn.ac.uk/d.j.benson/pages/html/dx7.html). The `.JPG` backdrop tiles in `resources/backdrops`
are from Propaganda by Bowie J. Poag
([PropagandaTiles](https://github.com/BenjaminHCCarr/PropagandaTiles)), free to use under the GNU GPL v2.
The Guitar instrument (`src/audio/GuitarSynth.*`) is adapted from Revitar 2 (C. Lawrence Zitnick III,
Hermann Seib, Asseca, Markus Kitsinger; [Revitar2](https://github.com/SwooshyCueb/Revitar2)), under the
Mozilla Public License 2.0 (those files stay MPL-2.0). The samples in `resources/samples/lmms` are from
[LMMS](https://github.com/LMMS/lmms) (its `data/samples`; GNU GPL v2 or later).
The One instrument's engine (`vendor/oxo_synth2`) is the EngineCore of
[oxo_synth2](https://github.com/chab/oxo_synth2) (Francois Chabloz, sl23), MIT. Synth1 is the work of
Daichi Laboratory; neither oxo_synth2 nor Citrux is affiliated with or endorsed by it, and no Synth1
code or artwork is included: `.sy1` files are read for compatibility.
Squee reads ESQ-1 / SQ-80 program dumps for compatibility; Ensoniq is not affiliated with Citrux, and
no code, wave data or programs of those instruments (or of any recreation of them) are included.
The `.sy1` banks in `resources/sy1` are the authors' files, unchanged, each with its readme (from the
synth1_202202 collection on archive.org): AZur Studio 1-3 by AZur Studio (bji.yukihotaru.com),
CC0 1.0 (public domain); Synthhunter by Christoph Mueller ("feel free to redistribute them and to use
them in your own music"); Lunatique's bank by Rob "Lunatique" Chang (www.ethereality.info),
redistributed with its readme as it asks.

The Vocal instrument links MBROLA (`vendor/MBROLA-master`), which is under the GNU Affero General
Public License, version 3: the program built with it is distributed under the AGPL-3.0 as a whole
(the GPL-3 parts allow that combination). The included MBROLA voice, us1 (Babel Technology SA,
Faculté polytechnique de Mons), is not under the GPL: its own licence
(`resources/voices/us1/license.txt`) allows using it only with MBROLA and copying it freely when no
charge is made, with that notice; it may not be sold, or be part of a product that is sold, without
permission from its owner. Other MBROLA voices come with their own licences.

**No warranty.** Citrux is provided "as is", without any warranty, and you use it at your own risk.
The author is not responsible for any damage it may cause: lost or corrupted songs and files,
hearing or equipment damage from loud or unexpected sound, or anything else. This is what the
license says in its sections 15 (Disclaimer of Warranty) and 16 (Limitation of Liability); keep
backups of your work and keep the volume at a safe level.
