#!/usr/bin/env python3
"""MCP server (stdio) that lets an AI assistant make music in a running Citrux.

It speaks JSON-RPC 2.0 / MCP on stdin/stdout and forwards each tool call as a text command to
the DAW's remote-control socket (see src/Remote.h and src/Remote.cpp). Standard library only.

    claude mcp add ds-daw -- python3 tools/ds-daw-mcp.py      (or use the project's .mcp.json)
"""
import json
import os
import re
import socket
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
PROTOCOL_VERSIONS = ["2025-06-18", "2025-03-26", "2024-11-05"]


def effect_types():
    """The effect type IDs, read from the app's own list (src/audio/Effects.cpp EffectTypes), so the
    tool always offers every effect; the list below is the fallback when the source is not there."""
    try:
        with open(os.path.join(ROOT, "src", "audio", "Effects.cpp"), encoding="utf-8") as f:
            src = f.read()
        body = src[src.index("const std::vector<EffectType>& EffectTypes()"):]
        ids = re.findall(r'^\s*\{"([a-z0-9]+)", "[^"]*", "', body, re.M)
        if ids:
            return ids
    except (OSError, ValueError):
        pass
    return ["echo", "voicechanger", "vocoder", "tempodelay", "filter", "highpass", "lowpass", "pitchshift", "noise", "glitch", "reverb", "convolution", "shimmer", "compressor", "transient", "distortion", "waveshaper", "chorus", "flanger", "vibrato", "stereo", "mono", "analyzer", "oscilloscope", "sidechain", "stereoscope", "multiband", "squash", "lfo", "random", "follower", "steps", "chord", "arp", "glide", "notecircle", "drumcircle", "route", "notedelay", "recorder", "player", "stepseq", "pattern", "tracker", "velocity", "pitch", "scale", "noterandom", "geq", "binaural", "samplereducer", "preamp", "overdrive", "guitarphaser", "guitarreverb", "overdrive2", "distortion1", "wah", "spectral", "sfreeze", "ssmear", "srobot", "swhisper", "sgate", "freqshift", "ringmod", "curvegate", "wowflutter", "guitardelay", "guitarchorus", "limiter"]


EFFECT_TYPES = effect_types()


def socket_path():
    if os.environ.get("DSDAW_SOCKET"):
        return os.environ["DSDAW_SOCKET"]
    rt = os.environ.get("XDG_RUNTIME_DIR")
    return os.path.join(rt, "ds-daw2.sock") if rt else "/tmp/ds-daw2-%d.sock" % os.getuid()


class DawError(Exception):
    pass


def daw(*words):
    """Send one command to the DAW, return the decoded JSON reply (raises DawError)."""
    line = " ".join(word(w) for w in words) + "\n"
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.settimeout(15)
    try:
        s.connect(socket_path())
    except OSError:
        s.close()
        raise DawError("Citrux is not running (no socket at %s). Use daw_launch to start it." % socket_path())
    try:
        s.sendall(line.encode())
        buf = b""
        while not buf.endswith(b"\n"):
            chunk = s.recv(65536)
            if not chunk:
                break
            buf += chunk
    finally:
        s.close()
    if not buf:
        raise DawError("the DAW closed the connection without answering")
    reply = json.loads(buf.decode())
    if not reply.get("ok"):
        raise DawError(reply.get("error", "unknown error"))
    reply.pop("ok", None)
    return reply


def value(v):
    """Plain text of a value: booleans as 1/0, numbers as is (quoting is done by word)."""
    if isinstance(v, bool):
        return "1" if v else "0"
    if isinstance(v, float):
        return repr(round(v, 6))
    return str(v).replace('"', "'").replace("\n", " ")


def word(v):
    """One protocol word, in double quotes when it contains spaces (also 'name=a b')."""
    s = value(v)
    return '"%s"' % s if (not s or re.search(r"\s", s)) else s


NOTE_RE = re.compile(r"^\s*([A-Ga-g])([#b]?)(-?\d+)\s*$")
PITCH = {"c": 0, "d": 2, "e": 4, "f": 5, "g": 7, "a": 9, "b": 11}


def midi_key(n):
    if isinstance(n, (int, float)):
        return int(n)
    m = NOTE_RE.match(str(n))
    if not m:
        raise DawError("bad note '%s' (use a MIDI number 0-127 or a name like C4, F#3, Bb2; C4 = 60)" % n)
    key = (int(m.group(3)) + 1) * 12 + PITCH[m.group(1).lower()] + {"#": 1, "b": -1, "": 0}[m.group(2)]
    if not 0 <= key <= 127:
        raise DawError("note '%s' is outside 0-127" % n)
    return key


def note_words(notes):
    out = []
    for n in notes:
        if not isinstance(n, dict):
            raise DawError("each note must be an object {note, start, length, velocity}")
        key = midi_key(n.get("note", n.get("key")))
        out.append("%d:%s:%s:%d" % (key, repr(float(n["start"])), repr(float(n.get("length", 1))), int(n.get("velocity", 100))))
    return out


def opts(d, mapping):
    """{arg: value} -> ['name=value', ...] for the keys present in mapping {arg: protocol name}."""
    return ["%s=%s" % (mapping[k], value(v)) for k, v in d.items() if k in mapping and v is not None]


# ---------------------------------------------------------------- tools

def t_launch(a):
    try:
        daw("state")
        return {"already_running": True}
    except DawError:
        pass
    exe = os.path.join(ROOT, "citrux")
    if not os.access(exe, os.X_OK):
        raise DawError("%s not found; build it with make in %s" % (exe, ROOT))
    log = open(os.path.join(os.environ.get("XDG_RUNTIME_DIR", "/tmp"), "ds-daw2.log"), "ab")
    subprocess.Popen([exe], cwd=ROOT, stdin=subprocess.DEVNULL, stdout=log, stderr=log, start_new_session=True)
    for _ in range(100):  # loading the SoundFont takes a moment
        time.sleep(0.2)
        try:
            daw("state")
            return {"started": True}
        except DawError:
            pass
    raise DawError("started citrux but it did not open its socket within 20 s (see %s)" % log.name)


def t_state(a):
    s = daw("state")
    if not a.get("all_channels"):  # keep the overview short: channels that differ from an idle default
        used = {p["channel"] for p in s["patterns"]}
        s["channels"] = [c for c in s["channels"]
                         if c["channel"] in used or c["type"] == "sample" or c.get("effects") or c["mute"] or c["solo"]
                         or abs(c["volume_db"]) > 0.05 or abs(c["pan"]) > 0.001]
        s["note"] = "channels list shows only channels in use; pass all_channels=true for all 32"
    return s


def t_instruments(a):
    if a.get("samples"):
        return daw("samples")
    if a.get("dx7"):
        return daw("dx7_voices", *([a["query"]] if a.get("query") else []))
    if a.get("wavetables"):
        return daw("wavetables")
    sf = ["soundfont=%s" % value(a["soundfont"])] if a.get("soundfont") else []
    return daw("presets", *(sf + (a.get("query", "").split() or [])))


def t_effects(a):
    return daw("effects")


def t_new_song(a):
    return daw("new", *([a["bpm"]] if a.get("bpm") else []))


def t_tempo(a):
    return daw("bpm", a["bpm"])


def t_instrument(a):
    ch = a["channel"]
    voice = a.get("fm_voice") or a.get("dexed_voice")
    params = a.get("fm_params") or a.get("dexed_params")
    if a.get("fm") or a.get("dexed") or voice or params: # FM (Dexed)
        words = ["voice=%s" % value(voice)] if voice else []
        return daw("fm", ch, *(words + ["%s=%s" % (k, value(v)) for k, v in (params or {}).items()]))
    if a.get("slicer") or a.get("slicer_params") or a.get("slicer_dump"): # beat slicer
        words = [a["slicer"]] if isinstance(a.get("slicer"), str) else []
        r = daw("slicer", ch, *(words + ["%s=%s" % (k, value(v)) for k, v in (a.get("slicer_params") or {}).items()]))
        return daw("slicer_dump", ch) if a.get("slicer_dump") else r
    if a.get("drums") or a.get("drum_pads"): # Drum Synth (our synthesized drum machine)
        r = daw("drums", ch, *(["reset"] if a.get("drums") == "reset" else []))
        for pad, settings in (a.get("drum_pads") or {}).items():
            r = daw("drum_pad", ch, pad, *["%s=%s" % (k, value(v)) for k, v in (settings or {}).items()])
        return r
    if a.get("additive") or a.get("additive_params"): # Additive: 16 sine partials
        return daw("additive", ch, *["%s=%s" % (k, value(v)) for k, v in (a.get("additive_params") or {}).items()])
    if a.get("spectral") or a.get("spectral_params"): # Spectral: a painted picture of the sound
        return daw("spectral", ch, *["%s=%s" % (k, value(v)) for k, v in (a.get("spectral_params") or {}).items()])
    if a.get("chip") or a.get("chip_params"): # Chip: 4-bit sound chips
        return daw("chip", ch, *["%s=%s" % (k, value(v)) for k, v in (a.get("chip_params") or {}).items()])
    if a.get("noise") or a.get("noise_params"): # Noise Generator
        return daw("noise", ch, *["%s=%s" % (k, value(v)) for k, v in (a.get("noise_params") or {}).items()])
    if a.get("oldtimer") or a.get("oldtimer_params"): # Oldtimer: a classic three-oscillator mono synth
        return daw("oldtimer", ch, *["%s=%s" % (k, value(v)) for k, v in (a.get("oldtimer_params") or {}).items()])
    if a.get("acid") or a.get("acid_params"): # Acid: a mono bass-line synth (goes with the Pattern effect)
        return daw("acid", ch, *["%s=%s" % (k, value(v)) for k, v in (a.get("acid_params") or {}).items()])
    if a.get("one") or a.get("one_params") or a.get("one_sy1") or a.get("one_bank"): # One: classic VA, plays .sy1 patches
        words = ["sy1=%s" % a["one_sy1"]] if a.get("one_sy1") else []
        words += ["bank=%s" % a["one_bank"]] if a.get("one_bank") else []
        words += ["patch=%s" % a["one_patch"]] if a.get("one_patch") else []
        words += ["preset=%s" % a["one"]] if isinstance(a.get("one"), str) else []
        return daw("one", ch, *(words + ["%s=%s" % (k, value(v)) for k, v in (a.get("one_params") or {}).items()]))
    if a.get("squee") or a.get("squee_params") or a.get("squee_syx"): # Squee: an 80s three-oscillator wavetable synth, plays .syx program dumps
        words = ["syx=%s" % a["squee_syx"]] if a.get("squee_syx") else []
        words += ["patch=%s" % a["squee_patch"]] if a.get("squee_patch") else []
        words += ["preset=%s" % a["squee"]] if isinstance(a.get("squee"), str) else []
        return daw("squee", ch, *(words + ["%s=%s" % (k, value(v)) for k, v in (a.get("squee_params") or {}).items()]))
    if a.get("pad") or a.get("pad_params"): # Pad: FFT-built wide partials
        words = ["preset=%s" % a["pad"]] if isinstance(a.get("pad"), str) else []
        return daw("pad", ch, *(words + ["%s=%s" % (k, value(v)) for k, v in (a.get("pad_params") or {}).items()]))
    if a.get("guitar") or a.get("guitar_params"): # Guitar: Revitar 2's modelled strings
        gp = dict(a.get("guitar_params") or {})
        words = []
        if isinstance(a.get("guitar"), str): words.append("preset=%s" % a["guitar"])
        return daw("guitar", ch, *(words + ["%s=%s" % (k, value(v)) for k, v in gp.items()]))
    if a.get("string") or a.get("string_params"): # String: a plucked string (waveguide)
        return daw("string", ch, *["%s=%s" % (k, value(v)) for k, v in (a.get("string_params") or {}).items()])
    if a.get("mono") or a.get("mono_params"): # Mono bass synth
        return daw("mono", ch, *["%s=%s" % (k, value(v)) for k, v in (a.get("mono_params") or {}).items()])
    if a.get("wavetable2") or a.get("wavetable2_params"): # Wavetable 2: warps, sub / noise, two filters, mod matrix
        words = ["preset=%s" % a["wavetable2"]] if isinstance(a.get("wavetable2"), str) else []
        return daw("wavetable2", ch, *(words + ["%s=%s" % (k, value(v)) for k, v in (a.get("wavetable2_params") or {}).items()]))
    if a.get("wavetable") or a.get("wavetable_params"):
        return daw("wavetable", ch, *["%s=%s" % (k, value(v)) for k, v in (a.get("wavetable_params") or {}).items()])
    if a.get("hexwave") or a.get("hexwave_params"):
        return daw("hexwave", ch, *["%s=%s" % (k, value(v)) for k, v in (a.get("hexwave_params") or {}).items()])
    if a.get("sample"):
        return daw("sample", ch, a["sample"], *opts(a, {"root": "root", "oneshot": "oneshot", "reverse": "reverse", "attack_ms": "attack",
                                                         "release_ms": "release", "start_percent": "start", "end_percent": "end"}))
    if a.get("program") is None:
        raise DawError("give program (and bank, default 0; drums: bank 128) or sample")
    words = ["soundfont=%s" % value(a["soundfont"])] if a.get("soundfont") else []
    words += ["%s=%s" % (k, value(v)) for k, v in (a.get("soundfont_envelope") or {}).items()]
    return daw("instrument", ch, a.get("bank", 128 if ch == 10 else 0), a["program"], *words)


def t_write_pattern(a):
    pid = a.get("pattern_id")
    if pid is None:
        if a.get("channel") is None:
            raise DawError("a new pattern needs a channel")
        r = daw("pattern_new", a["channel"], a.get("length_beats", 16), *( [a["name"]] if a.get("name") else []))
        pid = r["id"]
    else:
        edits = opts(a, {"name": "name", "channel": "channel", "length_beats": "length"})
        if edits:
            daw("pattern_edit", pid, *edits)
    notes = a.get("notes") or []
    mode = a.get("mode", "replace")
    if notes or mode == "replace":
        r = daw("notes", pid, mode, *note_words(notes))
    else:
        r = {}
    return {"pattern_id": pid, "notes_in_pattern": r.get("notes")}


def t_get_pattern(a):
    return daw("pattern", a["pattern_id"])


def t_delete_pattern(a):
    return daw("pattern_delete", a["pattern_id"]) or {"deleted": a["pattern_id"]}


def t_arrange(a):
    clear = a.get("clear")
    if clear is True:
        daw("clips_clear")
    elif isinstance(clear, int) and not isinstance(clear, bool):
        daw("clips_clear", clear)
    ids = []
    for c in a.get("clips", []):
        start = (c["start_bar"] - 1) * 4 if "start_bar" in c else c.get("start_beat", 0)
        length = [c["length_bars"] * 4] if c.get("length_bars") else ([c["length_beats"]] if c.get("length_beats") else [])
        ids.append(daw("clip", c["track"], c["pattern_id"], start, *length)["id"])
        if c.get("repeat", 1) > 1:  # back-to-back copies
            plen = length[0] if length else daw("pattern", c["pattern_id"])["length_beats"]
            for r in range(1, int(c["repeat"])):
                ids.append(daw("clip", c["track"], c["pattern_id"], start + r * plen, *length)["id"])
    for t in a.get("track_names", []):
        daw("track", t["track"], t["name"])
    return {"clip_ids": ids}


def t_delete_clip(a):
    return daw("clip_delete", a["clip_id"])


def target(a):  # a send bus ("bus2") or a channel (0 = master)
    return "bus%d" % a["bus"] if a.get("bus") else a.get("channel", 0)


def t_mixer(a):
    if a.get("add_bus"):
        r = daw("bus_add")
        if not any(k in a for k in ("volume_db", "pan", "mute")):
            return r
        a = dict(a, bus=r["bus"])
    sends = ["send%s=%s" % (b, value(v)) for b, v in (a.get("sends") or {}).items()]
    return daw("mixer", target(a), *(opts(a, {"volume_db": "volume", "pan": "pan", "mute": "mute", "solo": "solo", "pre": "pre", "route": "route", "pitch": "pitch"}) + sends))


def t_effect(a):
    act, ch = a["action"], target(a)
    params = ["%s=%s" % (k, value(v)) for k, v in (a.get("params") or {}).items()]
    if a.get("bypass") is not None:
        params.append("bypass=%s" % value(a["bypass"]))
    if act == "add":
        return daw("fx_add", ch, a["type"], *params)
    if act == "set":
        return daw("fx_set", ch, a["index"], *params)
    if act == "remove":
        return daw("fx_remove", ch, a["index"])
    if act == "clear":
        return daw("fx_clear", ch)
    if act in ("up", "down"):
        return daw("fx_move", ch, a["index"], act)
    raise DawError("action must be add, set, remove or clear")


def t_automate(a):
    if a.get("list_targets_for_channel") is not None:
        return daw("auto_targets", a["list_targets_for_channel"])
    if a.get("clear"):
        return daw("auto_clear", *([a["target"]] if a.get("target") else []))
    pts = ["%g:%g" % (p[0], p[1]) for p in (a.get("points") or [])]
    return daw("auto", a["target"], *pts)


def t_quantize(a):
    keys = {"grid": "grid", "start": "start", "strength_percent": "strength", "sensitivity_percent": "sensitivity",
            "end": "end", "end_strength_percent": "endstrength", "swing_percent": "swing", "scale": "scale", "root": "root",
            "direction": "dir"}
    return daw("quantize", a["pattern_id"], *opts(a, keys))


def t_groove(a):
    if a.get("global_amount_percent") is not None:
        daw("grooveamount", a["global_amount_percent"])
    if a.get("pattern_id") is None:
        return daw("grooves")
    words = []
    if a.get("groove"):
        words.append(a["groove"])
    if a.get("midi"):
        words.append("midi=" + a["midi"])
    keys = {"base": "base", "quantize_percent": "quantize", "timing_percent": "timing", "random_percent": "random",
            "velocity_percent": "velocity"}
    words += opts(a, keys)
    if a.get("action"):
        words.append(a["action"])
    return daw("groove", a["pattern_id"], *words)


def t_transport(a):
    act = a["action"]
    if act == "play":
        words = [a["mode"]] if a.get("mode") else []
        if a.get("from_bar"):
            words.append((a["from_bar"] - 1) * 4)
        return daw("play", *words)
    if act in ("pause", "stop"):
        return daw(act)
    raise DawError("action must be play, pause or stop")


def t_remove_channel(a):
    return daw("channel_remove", a["channel"])


def t_select(a):
    return daw("select", a["channel"])


def t_save(a):
    return daw("save")


def t_songs(a):
    return daw("songs")


def t_save_song(a):
    return daw("song_save", a["name"])


def t_export_wav(a):
    return daw("export_wav", *([a["path"]] if a.get("path") else []))


def t_load_song(a):
    return daw("song_load", a["name"])


NOTE_SCHEMA = {
    "type": "object",
    "properties": {
        "note": {"type": ["integer", "string"], "description": "MIDI key 0-127 or name (C4 = 60, F#3, Bb2)"},
        "start": {"type": "number", "description": "beats from the pattern start (0 = first beat, 0.5 = eighth note later)"},
        "length": {"type": "number", "description": "beats (1 = quarter note, 0.25 = sixteenth)"},
        "velocity": {"type": "integer", "minimum": 1, "maximum": 127},
    },
    "required": ["note", "start", "length"],
}
CH = {"type": "integer", "minimum": 1, "maximum": 32, "description": "rack channel 1-32 (10 = GM drums)"}
CH0 = {"type": "integer", "minimum": 0, "maximum": 32, "description": "rack channel 1-32, or 0 = master bus"}


def tool(name, fn, desc, props=None, required=None):
    return {"name": name, "fn": fn, "description": desc,
            "inputSchema": {"type": "object", "properties": props or {}, "required": required or []}}


TOOLS = [
    tool("daw_launch", t_launch, "Start Citrux (opens its window) if it is not running yet."),
    tool("daw_state", t_state, "Overview: tempo, transport, channels in use (instrument, mixer, effects), patterns, tracks and clips.",
         {"all_channels": {"type": "boolean"}}),
    tool("daw_find_instruments", t_instruments,
         "Search the SoundFont presets by name (returns bank/program), list the WAV samples with samples=true, "
         "or search the DX7 voices for FM (Dexed) with dx7=true (banks = .syx files in resources/dx7; "
         "use them with daw_set_instrument fm_voice=\"bank/NAME\"), or list the wavetables for the Effect wavetable synth "
         "with wavetables=true.",
         {"query": {"type": "string", "description": "e.g. 'bass', 'piano', 'pad', 'string'"}, "samples": {"type": "boolean"},
          "dx7": {"type": "boolean"}, "wavetables": {"type": "boolean"},
          "soundfont": {"type": "string", "description": ".sf2 to search (name in resources/soundfonts); default TimGM6mb"}}),
    tool("daw_list_effects", t_effects, "Effect types with their parameters, ranges, choices and presets."),
    tool("daw_new_song", t_new_song, "Clear everything (song, rack, effects, mixer): an empty rack. Asks no confirmation.",
         {"bpm": {"type": "number"}}),
    tool("daw_set_tempo", t_tempo, "Set the tempo.", {"bpm": {"type": "number", "minimum": 20, "maximum": 400}}, ["bpm"]),
    tool("daw_set_instrument", t_instrument,
         "Or the Slicer (slicer=\"drumloops/breakbeat1.flac\", a WAV or FLAC loop in resources/samples): it cuts the loop at its "
         "transients, slice 1 on key 60 (C4), slice 2 on 61...; slicer_dump=true writes the slices into the channel's "
         "pattern (the loop plays back; rearrange the notes for new grooves); slicer_params: sliceby transients|1/4grid|"
         "1/8grid|1/16grid, sensitivity %, beats 1..64, pitch st, fittotempo, attack / decay ms, declick, playtoend, gate, volume dB. "
         "Or the Drum Synth (drums=true, or \"reset\" for the default kit again): 48 synthesized drum pads (no samples); "
         "the default kit plays every General MIDI drum (keys 35-81), so write drum patterns with GM keys "
         "(36 kick, 38 snare, 42 closed hat, 46 open hat, 49 crash, toms 41-50, 60-64 bongos / congas, 65-66 timbales, "
         "67-68 agogo, 69 cabasa, 70 maracas, 71-72 whistles, 73-74 guiro, 75 claves, 76-77 wood blocks, 78-79 cuica, 80-81 triangle). "
         "drum_pads = {\"<pad 1-48>\": {model: kick|snare|clap|closed hat|open hat|cymbal|tom|rim|cowbell|shaker|clave|zap|"
         "conga|timbale|bell|tambourine|whistle|guiro|wood block|cuica|vibraslap, key: a GM drum key 35-81 or none (or its GM name), "
         "level dB, pan -100..100, tune st, decay ms, tone %, snap % (their meaning depends on the model: pitch drop, brightness, "
         "click, noise, slap, trill, scrape speed), highpass Hz (20 = off), drive %, velocity %, choke 0-8}}; daw_state lists the pads (pad 1 = key 36 "
         "kick, ..., pads 17-47 the rest of GM). "
         "Or Spectral (spectral=true, spectral_params): a sound painted as a picture (the user paints it in the Instrument window): "
         "shape organ|bell|sweep|pad|riser|clear; sync 0 time / 1 tempo, length s, beats 0-8 (1/4 beat .. 16 bars), loop 0 off / 1 whole / 2 section, "
         "loopstart / loopend %, range 2-8 octaves, tone/noise %, harmonicsnap 0/1, attack, decay, sustain, release, velocity, volume. "
         "Or Additive (additive=true, additive_params): 16 sine partials: shape sine|saw|square|triangle|organ|bell|clear, "
         "partials \"100,50,33,...\" (percent, 1st = the note), or partial1..partial16 %; stretch % (+-100: off the harmonic series, bells), "
         "brightness % (+-100: tilt), oddeven % (-100 = odd only, +100 = even only), damping % (high partials die away sooner), "
         "attack / decay / release ms, sustain %, velocity %, volume dB; a second set B (shape_b, partials_b or bpartial1..16) "
         "and morph % (0 = A, 100 = B, partial by partial), morphenv % (+-100: how far each note moves it), morphtime ms. "
         "Or Chip (chip=true, chip_params): 4-bit sound chips: chip 2a03|dmg|sn76489|ay38910 (volume curve, noise, clock), "
         "channel pulse|triangle|wave|noise|buzzer, duty 12.5%|25%|50%|75%, wave saw|sine|square|organ|bass|softtriangle|narrowpulse|vocal, "
         "noisemode long(hiss)|short(metallic), noiserate 0-15, noisebykey, buzzer sawdown|sawup|triangle; volume 0-15, attack / decay / "
         "release in frames (60 Hz), sustain 0-15; arpeggio off|major|minor|octave|power|major7|minor7|sus4|diminished|5th+oct, arpspeed "
         "frames (fr), sweep st (+-48, lasers, kicks), sweeptime frames, vibrato ct, vibratorate Hz, vibratodelay frames, dutysweep frames; "
         "framerate 60hz|50hz(pal), tuning exact|chipclock, consolefilter, poly, output dB. "
         "Or the Noise Generator (noise=true, noise_params): type white|pink|brown|blue|violet|grey|velvet|crackle|"
         "digital (sample-and-hold at the note's pitch)|pitched (a resonant band at the note)|wind|ocean|rain, density %, "
         "speed % (wind / ocean), resonance % (pitched / wind), width %, cutoff Hz, filterreso %, keytrack %, highpass Hz, "
         "attack / decay / release ms, sustain %, velocity %, volume dB (risers, hats, textures, ambience). "
         "Or Oldtimer (oldtimer=true, oldtimer_params): a classic 1970s-style three-oscillator mono synth: tune ct, glide ms, "
         "glideon, modmix % (osc 3 <-> noise), modwheel %, oscmod, filtermod, osc3control (off: osc 3 is a free "
         "LFO), keyboard1 / keyboard2 (filter key tracking 1/3, 2/3), decayswitch (release = decay), notepriority low|last|high, "
         "bendrange st; range1..3 LO|32'|16'|8'|4'|2', wave1/2 triangle|trisaw|saw|square|widepulse|narrowpulse (wave3: "
         "reversesaw instead of trisaw), freq2 / freq3 -7..7 st; osc1on..osc3on and osc1..osc3 0-10, feedbackon / feedback 0-10 "
         "(the output fed back: overdrive), noiseon / noise 0-10, noisecolor white|pink; cutoff Hz, emphasis 0-10 (10: "
         "self-oscillation), contouramount 0-10, filterattack / filterdecay ms, filtersustain 0-10, loudattack / louddecay ms, "
         "loudsustain 0-10; volume dB, a440, drift %. "
         "Or Acid (acid=true, acid_params): a mono bass-line synth: wave saw/square, tuning st, cutoff Hz, resonance %, "
         "envmod %, decay ms, accent %, slidetime ms, drive %, volume dB, filter ladder/diode/circuit; velocity 100+ = accent, overlapping notes "
         "slide; pair it with the 'pattern' note effect (a 16/32-step bass line). "
         "Or the String (string=true, string_params): a plucked string (waveguide model): decay s, color %, "
         "position % (where it is plucked: low = near the bridge, bright), stiffness % (piano-wire overtones), tension % "
         "(hard plucks start sharp), norm on|off (every note rings Decay), gate on|off (release damps; release ms), velocity %, "
         "widen %, body none|guitar|harp|koto|mandolin, bodyamount %, volume dB. "
         "Or One (one=true, or one='preset name'; one_sy1='/path/patch.sy1' loads a Synth1 patch file; one_bank + one_patch: a shipped bank's patch by name or "
         "number, banks: 'AZur Studio 1'..'3' (CC0; basses, leads, FX), 'Christoph Mueller Synthhunter', 'Lunatique' (arps, pads, FX); one_params): "
         "a classic two-oscillator virtual-analog synth (the engine of oxo_synth2, a recreation of Synth1). Params (names "
         "squashed, values as the patch stores them, a choice by its name or index): osc1wave sine|saw|pulse|triangle, "
         "osc1detune / osc1fm (osc 2 modulates osc 1) / sublevel 0-127, subwave, osc2wave saw|pulse|triangle|noise, osc2pitch 0-127 (64 = 0 st), "
         "osc2fine, sync / ringmod / osc2keytrack on|off, oscmix 0-127 (0 = osc 1, 127 = osc 2), pulsewidth, keyshift -24..24; filtertype "
         "lp12|lp24|hp12|bp12|lpdl, cutoff, resonance, filterenvamount (64 = 0), filterkeytrack, saturation, filterattack / "
         "decay / sustain / release; ampattack / decay / sustain / release, ampgain, ampvelocity, pan (64 = centre), volume (64 = 0 dB); "
         "modenv on|off, modenvto osc2pitch|fm|pulsewidth, modenvamount (64 = 0), modenvattack / decay; lfo1 / lfo2 on|off, "
         "lfo1to osc2|osc1+2|filter|amp|pulsewidth|fm|pan, lfo1wave, lfo1speed, lfo1depth, lfo1temposync; playmode "
         "poly|mono|legato, portamento, unison on|off, unisonvoices 2-8, unisondetune; arpeggiator on|off, arporder, arprange, "
         "arpstep (e.g. 1/16); effect on|off, effecttype, delay / chorus on|off with their settings. The reply lists every "
         "parameter with its readout. "
         "Or the Pad (pad=true, or pad='preset name' e.g. 'Warm Strings', 'Choir', 'Glass', 'Dark Drone'; pad_params): "
         "an FFT additive synth (PADsynth idea): 16 partials, each a band of frequencies (lush, chorused: pads, choirs, "
         "strings); shape sine|saw|square|organ|choir|glass|clear sets the partials, partial1..partial16 %, width cents "
         "(1-400: 5 clean, 40 lush, 150 noisy), widthscale % (100: the same width in cents up the series), profile "
         "gauss|flat|twin, stretch / brightness / oddeven -100..100, stereo %, length short|medium|long, attack / decay / "
         "release ms, sustain %, velocity %, volume dB; a second set B (shape_b, bpartial1..16 %) and morph % (0 = A, "
         "100 = B, every frequency's level blended), morphenv % (+-100: how far each note moves it), morphtime ms. "
         "Or the Guitar (guitar=true, or guitar='preset name' e.g. 'CLN-Acoustic Chrd', 'ELCT-Rawk Solo', 'BAS-Precision'; "
         "guitar_params): six modelled strings (Revitar 2), notes 12-96; mode poly|mono|chord (mono: slides between "
         "notes, hammer-ons when slide < 20; chord: each key strums a chord, chords shapes|keys, chord major|minor|powerf|"
         "7th|..., strum up|alternate|down, strumspeed %), pickposition / pickwidth / pickstiffness / pickspeed / pickvolume %, "
         "picknoise on|off, stringtype / stringdamping / bridgedamping / palmmute / palmposition / slap %, sustain on|off, "
         "tuning cents, body 0-5 (body1..body6), bodylevel / sympathetic / pickupposition %, slide / vibrato / vibratorate %, "
         "volume %. Presets: CLN- acoustic, ELCT- electric (use a distortion / amp effect), FX-, BAS- bass. "
         "Or the Mono bass synth (mono=true, mono_params): pitch st, wave % (saw -> pulse), width %, lfotopitch / lfotowave / "
         "lfotowidth %, osclfospeed Free|1/32|1/16|1/8 T|1/8|1/4 T|1/4|1/2|1 bar|2 bars|4 bars, osclforate Hz, subosc %, legato, "
         "portatime ms, gain dB, ampvelocity %, attack / decay / release ms, sustain %, cutoff Hz, resonance %, filterdrive %, "
         "keytrack %, filtervelocity %, envelope -100..100 %, filterlfo %, filterlfospeed, filterlforate Hz, saw2 % (a second, detuned saw), "
         "detune ct, filtermode Low pass|High pass, useampadsr (off: filterattack / filterdecay / filterrelease ms, filtersustain %), moddepth %, "
         "modcolor % (chorus -> flanger), drive %. e.g. {\"cutoff\": 250, \"resonance\": 80, \"envelope\": 80, \"subosc\": 50}. "
         "Give a channel a SoundFont preset (bank/program; channel 10 drums use bank 128; each channel has its own "
         ".sf2: soundfont=, and an optional ADSR: soundfont_envelope), a WAV sample (sampler) or "
         "the HexWave synth (hexwave=true, hexwave_params e.g. {\"wave\": \"saw\", \"cutoff\": 1200, \"resonance\": 40, "
         "\"filterenv\": 60, \"attack\": 5, \"release\": 300}; waves saw/square/triangle/altsaw/stairs; also peaktime, "
         "halfheight, zerowait, oscblevel, oscboctave -2..+2, oscbdetune, filterdecay, decay, sustain, volume; oscbwave sameasa/saw/square/triangle/altsaw/stairs; "
         "shape mod: shapetarget peaktime/halfheight/zerowait/peak+half, shapeosc a+b/a/b, shapeenv -100..100 %, shapedecay ms; "
         "LFO: lfowave sine/triangle/saw/square/random, lforate Hz, lfodelay ms, lfoshape %, lfopitch cents, lfocutoff %, lfoamp %; filtertype lowpass/low24db/highpass/bandpass/notch/ladder/diode/circuit, filterattack, filtersustain, "
         "filterrelease, keytrack %, vel>cutoff %, unison off/2..7, unisondetune ct, width %; filterenv -100..100; poly on/off, legato on/off, portatime ms; "
         "sublevel %, suboctave -1/-2, subwave square/sine, noiselevel %, noisedecay ms (5000 = no decay)) or "
         "FM (Dexed): an exact Yamaha DX7 (Dexed's engine; fm=true, fm_voice = a DX7 voice \"bank/NAME\" e.g. "
         "\"rom1a/E.PIANO 1\", \"rom1a:11\" (number in the bank), a name, or \"init\"; find voices with "
         "daw_find_instruments dx7=true; fm_params: engine modern|marki|opl (default marki), volume dB, bendrange "
         "semitones, wheelrange 0-99, wheeltopitch / wheeltoamp / wheeltoegbias on|off, op1..op6 on|off). "
         "Or the Effect wavetable synth (wavetable=true, wavetable_params): a / b = the tables of oscillators A and B "
         "(Basic shapes, PWM, Sync, Vowels, Harmonics, Saw stack, Junkyard, Crude Math I / II / III, Nickel, Graphite, or file:NAME), per oscillator (prefix a / b) "
         "position 0-100 %, level %, octave -3..+3, semitone, fine ct, unison 1-8, unisondetune ct, unisonspread %; "
         "positionenv -100..100 %, positiondecay ms, lfowave sine|triangle|saw|square|sampleandhold, lforate Hz, "
         "lfotoposition %, lfotopitch ct, lfotocutoff %, filter off|lowpass|bandpass|highpass, cutoff Hz, "
         "resonance %, filterenv %, filterdecay ms, attack / decay / release ms, sustain %, volume dB; "
         "PORTA: poly on|off (off = mono), legato on|off, portatime ms (mono only). "
         "e.g. {\"a\": \"Vowels\", \"aposition\": 30, \"aunison\": 5, \"positionenv\": 50, \"cutoff\": 4000}. "
         "Or Wavetable 2 (wavetable2=true or a preset name, wavetable2_params): a / b / c tables as above, or \"drawn\" "
         "(harmonic bars) or \"audio=/path/sound.wav\" (a table made from any WAV / FLAC / Ogg); per oscillator (prefix a / b / c; c level starts at 0) "
         "position %, warp off|sync|bendup|benddown|bendboth|mirror|pwm|fm (from the other osc; c from a)|quantize|fold, warpamount %, level %, "
         "octave, semitone, fine, pan, unison 1-8, unisondetune, unisonspread, phase, phaserandom, ringmod %, phasemod % "
         "(by the mod osc: modoscwave sine|triangle|saw|square, modoscpitch -24..24 st, modoscfine ct); sublevel %, subwave "
         "sine|triangle|square, suboctave -1|-2, noiselevel %, noisecolor %; filter1type / filter2type off|lowpass12|lowpass24|"
         "bandpass|highpass|notch|comb|combinverted|formant, filter1cutoff Hz, filter1resonance %, filter1drive %, filter1keytrack %, "
         "filter2cutoff / resonance / drive, filterrouting serial|parallel; ampattack/decay/sustain/release, env2..., env3...; "
         "lfo1wave sine|triangle|sawup|sawdown|square|sampleandhold|smoothrandom, lfo1sync on|off, lfo1rate Hz, lfo1division "
         "1/4|1/8|1/16|1/8t|1/4d|1bar..., lfo1retrigger, lfo2...; the stepper: steppersteps 2-16, steppersync, stepperrate Hz, stepperdivision, stepperglide %, "
         "stepperretrigger, step1..step16 -100..100 %; the mod matrix mod1..mod8: modNsource off|env2|env3|lfo1|lfo2|"
         "velocity|modwheel|key|random|ampenv|stepper, modNdestination pitch|aposition|awarp|apitch|alevel|adetune|b...|c...|sublevel|"
         "noiselevel|filter1cutoff|filter1resonance|filter1drive|filter2cutoff|filter2resonance|amp|pan|lfo1rate|lfo2rate|"
         "modoscpitch|stepperrate, "
         "modNamount -100..100 % (slot 1 starts as env2 -> filter1cutoff, amount 0); volume dB, velocity %, bendrange, poly, "
         "legato, portatime. e.g. {\"a\": \"Basic shapes\", \"awarp\": \"bendup\", \"awarpamount\": 40, "
         "\"mod2source\": \"lfo1\", \"mod2destination\": \"awarp\", \"mod2amount\": 50}.",
         {"channel": CH, "bank": {"type": "integer"}, "program": {"type": "integer"},
          "soundfont": {"type": "string", "description": "the channel's .sf2 (name in resources/soundfonts); default: the channel's own, else TimGM6mb_GM"},
          "soundfont_envelope": {"type": "object", "description": "SoundFont channel ADSR replacing the preset's: "
                                 "{\"envelope\": true, \"attack\": ms, \"decay\": ms, \"sustain\": %, \"release\": ms} "
                                 "(setting a stage turns it on)"},
          "sample": {"type": "string", "description": "path, absolute or relative to resources/samples"},
          "root": {"type": "integer", "description": "sampler: key that plays the sample unchanged (default 60)"},
          "oneshot": {"type": "boolean"}, "reverse": {"type": "boolean"}, "attack_ms": {"type": "number"},
          "release_ms": {"type": "number"}, "start_percent": {"type": "number"}, "end_percent": {"type": "number"},
          "hexwave": {"type": "boolean"}, "hexwave_params": {"type": "object"},
          "fm": {"type": "boolean"}, "fm_voice": {"type": "string"}, "fm_params": {"type": "object"},
          "wavetable": {"type": "boolean"}, "wavetable_params": {"type": "object"},
          "wavetable2": {"type": ["boolean", "string"]}, "wavetable2_params": {"type": "object"},
          "mono": {"type": "boolean"}, "mono_params": {"type": "object"},
          "string": {"type": "boolean"}, "string_params": {"type": "object"},
          "guitar": {"type": ["boolean", "string"]}, "guitar_params": {"type": "object"},
          "pad": {"type": ["boolean", "string"]}, "pad_params": {"type": "object"}, "one": {"type": ["boolean", "string"]}, "one_params": {"type": "object"}, "one_sy1": {"type": "string"}, "one_bank": {"type": "string"}, "one_patch": {"type": ["string", "integer"]},
          "squee": {"type": ["boolean", "string"], "description": "Squee: true, or a preset name (Glass Keys, Digital Strings, Formant Choir, Sync Lead, Thump Bass, Chime Pad, Brass Section, Grit Growl, Kalimba, AM Bells...)"},
          "squee_syx": {"type": "string", "description": "Squee: a .syx program dump (1 or 40 programs of the classic 80s format) to load"},
          "squee_patch": {"type": ["string", "integer"], "description": "Squee: the program in that .syx, by name or number (1 = the first)"},
          "squee_params": {"type": "object", "description": "Squee parameters in the classic units: osc1wave (Saw, Bell, Sine, Square, Pulse, Noise 1-3, Bass, Piano, "
                           "El piano, Voice 1-3, Kick, Reed, Organ, Synth 1-3, Formant 1-5, String, Brass, Clav, Chime, Mallet, Pluck, Log drum, Snare, Hi-hat...), "
                           "osc1octave -3..+5, osc1semitone 0..11, osc1fine 0..31, osc1level 0..63, osc1on, osc1pitchmod1source / osc1levelmod1source "
                           "(LFO 1-3, Env 1-4, Velocity, Velocity 2, Keyboard, Keyboard 2, Mod wheel, Pedal, Breath, Pressure, Off) with "
                           "osc1pitchmod1amount / osc1levelmod1amount -63..63 (also ...mod2...; osc2..., osc3...); cutoff 0..127 (a note number), "
                           "resonance 0..31, keytracking 0..63, filtermod1source / filtermod1amount, filtermod2...; env1..env4 l1 l2 l3 -63..63, "
                           "t1..t4 0..63, velocitylevel, t1velocity, keydecay (env4 is the amp); lfo1..lfo3 wave triangle|saw|square|noise, "
                           "frequency 0..63, l1, l2, delay, depthsource; finallevel, pan 0..15, sync, am, mono, glide 0..63, cycle, saturation %, "
                           "bendrange, volume dB"},
          "acid": {"type": "boolean"}, "acid_params": {"type": "object"},
          "oldtimer": {"type": "boolean"}, "oldtimer_params": {"type": "object"},
          "noise": {"type": "boolean"}, "noise_params": {"type": "object"},
          "chip": {"type": "boolean"}, "chip_params": {"type": "object"},
          "additive": {"type": "boolean"}, "additive_params": {"type": "object"},
          "spectral": {"type": "boolean"}, "spectral_params": {"type": "object"},
          "drums": {"type": ["boolean", "string"]}, "drum_pads": {"type": "object"},
          "slicer": {"type": "string"}, "slicer_params": {"type": "object"}, "slicer_dump": {"type": "boolean"}},
         ["channel"]),
    tool("daw_write_pattern", t_write_pattern,
         "Create a pattern (give channel, length_beats, name) or edit one (pattern_id), and write its notes. "
         "A pattern is MIDI for one channel that loops inside longer clips. mode replace (default) or add.",
         {"pattern_id": {"type": "integer"}, "channel": CH, "name": {"type": "string"},
          "length_beats": {"type": "number", "description": "4 beats = 1 bar; default 16"},
          "notes": {"type": "array", "items": NOTE_SCHEMA}, "mode": {"type": "string", "enum": ["replace", "add"]}}),
    tool("daw_get_pattern", t_get_pattern, "Notes of a pattern as [key, start, length, velocity, name].",
         {"pattern_id": {"type": "integer"}}, ["pattern_id"]),
    tool("daw_delete_pattern", t_delete_pattern, "Delete a pattern and its clips.", {"pattern_id": {"type": "integer"}}, ["pattern_id"]),
    tool("daw_arrange", t_arrange,
         "Place pattern clips on the playlist (tracks 1-16). start_bar is 1-based; a clip longer than its pattern loops it. "
         "repeat places back-to-back copies. clear=true removes all clips first (or a track number to clear one track).",
         {"clips": {"type": "array", "items": {"type": "object", "properties": {
             "track": {"type": "integer", "minimum": 1, "maximum": 16}, "pattern_id": {"type": "integer"},
             "start_bar": {"type": "number"}, "start_beat": {"type": "number"},
             "length_bars": {"type": "number"}, "length_beats": {"type": "number"}, "repeat": {"type": "integer"}},
             "required": ["track", "pattern_id"]}},
          "clear": {"type": ["boolean", "integer"]},
          "track_names": {"type": "array", "items": {"type": "object", "properties": {
              "track": {"type": "integer"}, "name": {"type": "string"}}, "required": ["track", "name"]}}}),
    tool("daw_delete_clip", t_delete_clip, "Remove one clip from the playlist.", {"clip_id": {"type": "integer"}}, ["clip_id"]),
    tool("daw_mixer", t_mixer,
         "Set a channel's (or the master's, channel 0, or a send bus's: bus=N) volume in dB (0 = unity, max +6), pan -1..1, "
         "mute, solo. Send buses (up to 4, next to the master; add_bus=true makes one) take the channels' post-fader sends: "
         "a channel's sends={\"1\": percent, \"2\": percent} (0 = off; one send per bus). Put reverb / delay on a bus with "
         "daw_effect bus=N and send several channels to it.",
         {"channel": CH0, "bus": {"type": "integer", "minimum": 1, "maximum": 4}, "add_bus": {"type": "boolean"},
          "volume_db": {"type": "number"}, "pan": {"type": "number"}, "mute": {"type": "boolean"}, "solo": {"type": "boolean"},
          "pitch": {"type": "number", "description": "master only (channel 0): every instrument this many semitones up / down, -12..12 (0.01 = 1 cent), the tempo kept"},
          "route": {"type": "integer", "description": "an audio clip's channel (a sample dropped on the playlist): 0 = master, 1-32 = into that channel's input (its effects, fader, sends)"},
          "pre": {"type": "boolean", "description": "the channel's sends pre-fader: taken before its fader, pan and mute (mute the dry channel, keep the reverb / delay)"},
          "sends": {"type": "object", "description": "send level per bus, e.g. {\"1\": 40, \"2\": 15} (percent)"}}),
    tool("daw_effect", t_effect,
         "Insert effects on a channel, the master (channel 0) or a send bus (bus=N): add (type + params), set (index + params/bypass), remove, clear, "
         "up / down (move effect `index`; note effects stay above audio effects). "
         "Indexes are 1-based in chain order. See daw_list_effects for types and parameter names. Effects with presets "
         "(e.g. binaural) take params {\"preset\": \"Studio, near field\"}; other params in the same call apply on top.",
         {"channel": CH0, "bus": {"type": "integer", "minimum": 1, "maximum": 4},
          "action": {"type": "string", "enum": ["add", "set", "remove", "clear", "up", "down"]},
          "type": {"type": "string", "enum": EFFECT_TYPES},
          "index": {"type": "integer"}, "params": {"type": "object", "description": "e.g. {\"sync\": \"1/8 D\", \"feedback\": 40}; convolution also takes {\"file\": \"resources/samples/...wav\"} (the impulse response, Source becomes Sample file)"},
          "bypass": {"type": "boolean"}},
         ["action"]),
    tool("daw_automate", t_automate,
         "Automation (Song mode): a lane moves one parameter over the song. target: vol:<ch> (dB; 0 = master, bN = bus N), "
         "pan:<ch> (-1..1), send:<ch>:<bus> (%), fx:<ch>:<effect n>:<type>:<param index>, mono|wt|hex|fm|sfenv|slicer:<ch>:<param "
         "index> (in the parameter's own units: Hz, ms, %...). points: [[beat, value], ...] joined by straight lines (they replace "
         "the lane's points). list_targets_for_channel=N lists what can be automated there; clear=true removes a lane (or all).",
         {"target": {"type": "string"}, "points": {"type": "array", "items": {"type": "array"}},
          "list_targets_for_channel": {"type": "string"}, "clear": {"type": "boolean"}}),
    tool("daw_groove", t_groove,
         "A pattern's groove: a feel (timing pushes / drags and accents) it plays with, its notes unchanged. Without "
         "pattern_id: lists the grooves. groove: a name from the list (e.g. \"Swing 16 58\", \"Head Nod\", \"Laid Back\", "
         "\"Pushed Hats\", \"Drunk Drummer\", \"Accents 4\") or \"none\"; midi: a MIDI file (a played drum loop) whose "
         "feel becomes a new groove, saved and used. base 1/4|1/8|1/8t|1/16|1/16t|1/32 (the grid its steps sit on: a 16th "
         "swing with base 1/8 swings the eighths); quantize_percent (notes first pulled to the grid), timing_percent, "
         "random_percent (up to 1/4 step, different each loop), velocity_percent (how much of its accents); "
         "global_amount_percent 0-130 for every pattern. action: extract (a groove from the pattern's notes, saved) or "
         "commit (the groove written into the notes, then off).",
         {"pattern_id": {"type": "integer"}, "groove": {"type": "string"}, "midi": {"type": "string"},
          "base": {"type": "string"}, "quantize_percent": {"type": "number"}, "timing_percent": {"type": "number"},
          "random_percent": {"type": "number"}, "velocity_percent": {"type": "number"},
          "global_amount_percent": {"type": "number"}, "action": {"type": "string", "enum": ["extract", "commit"]}},
         []),
    tool("daw_quantize", t_quantize,
         "Quantize all notes of a pattern: grid like 1/16, 1/12 (triplet) or 1/8d (dotted); start on/off with "
         "strength_percent (100 = exact) and sensitivity_percent (only notes this close to the grid move); end "
         "keep|snap|grid (length = one step) with end_strength_percent; swing_percent (100 = triplet shuffle); scale "
         "(major, naturalminor, harmonicminor, melodicminor, dorian, phrygian, lydian, mixolydian, locrian, "
         "majorpentatonic, minorpentatonic, blues, phrygiandominant, wholetone) with root (C..B) and direction "
         "nearest|up|down.",
         {"pattern_id": {"type": "integer"}, "grid": {"type": "string"}, "start": {"type": "boolean"},
          "strength_percent": {"type": "number"}, "sensitivity_percent": {"type": "number"},
          "end": {"type": "string", "enum": ["keep", "snap", "grid"]}, "end_strength_percent": {"type": "number"},
          "swing_percent": {"type": "number"}, "scale": {"type": "string"}, "root": {"type": "string"},
          "direction": {"type": "string", "enum": ["nearest", "up", "down"]}},
         ["pattern_id"]),
    tool("daw_transport", t_transport, "Play (song = playlist, pattern = loop the current pattern), pause or stop.",
         {"action": {"type": "string", "enum": ["play", "pause", "stop"]}, "mode": {"type": "string", "enum": ["song", "pattern"]},
          "from_bar": {"type": "number"}}, ["action"]),
    tool("daw_remove_channel", t_remove_channel,
         "Remove a channel from the rack and mixer, together with its patterns and clips (not the last channel).",
         {"channel": CH}, ["channel"]),
    tool("daw_select_channel", t_select, "Select a channel in the DAW window (0 = master) so the user sees it.", {"channel": CH0}, ["channel"]),
    tool("daw_save", t_save, "Write the autosave session now (it is also written when the DAW closes)."),
    tool("daw_list_songs", t_songs, "List saved songs (.dsong files in resources/songs) and the current song file."),
    tool("daw_save_song", t_save_song,
         "Save everything (notes, arrangement, instruments, samples, effects, mixer) as resources/songs/<name>.dsong. "
         "Overwrites a song with the same name.",
         {"name": {"type": "string", "description": "song name, e.g. 'night drive'"}}, ["name"]),
    tool("daw_load_song", t_load_song, "Open a saved song (replaces the current one without asking).",
         {"name": {"type": "string"}}, ["name"]),
    tool("daw_export_wav", t_export_wav,
         "Render everything in the playlist (start to the end of the last clip, plus up to 4 s of reverb / echo tails) "
         "into a 24-bit stereo WAV, faster than real time. Default path: resources/exports/<song name>.wav.",
         {"path": {"type": "string", "description": "a .wav path (optional)"}}),
]
BY_NAME = {t["name"]: t for t in TOOLS}

INSTRUCTIONS = """Citrux is a DAW with 32 channels, a playlist and a piano roll; SoundFont channels each have their
own .sf2 (default TimGM6mb, General MIDI) and an optional ADSR.
Workflow: daw_launch -> daw_state -> daw_new_song(bpm) -> daw_set_instrument per channel ->
daw_write_pattern (one per part) -> daw_arrange (clips on tracks) -> daw_effect/daw_mixer -> daw_transport play
-> daw_save_song(name) to keep it in resources/songs.
Times: beats (quarter notes), 4 beats = 1 bar, pattern note starts are relative to the pattern.
Besides SoundFont presets a channel can be a WAV sampler, the HexWave synth, FM (Dexed), an exact
Yamaha DX7 playing DX7 voices (daw_set_instrument fm=true, fm_voice), a wavetable synth
(daw_set_instrument wavetable=true, wavetable_params), Wavetable 2 with warps, two filters and a mod matrix
(wavetable2=true, wavetable2_params), Squee, an 80s three-oscillator wavetable synth that also loads
.syx program dumps of that era (squee=true or a preset, squee_syx, squee_patch, squee_params),
the Mono bass synth (mono=true, mono_params), or the
Drum Synth (drums=true, drum_pads): synthesized drums on every General MIDI drum key (35-81).
Channel 10 is GM drums (bank 128): 36 kick, 38 snare, 37 side stick, 39 clap, 42 closed hat, 44 pedal hat,
46 open hat, 41/43/45/47/48/50 toms, 49 crash, 51 ride, 54 tambourine, 56 cowbell.
The rack shows only the channels in use; a new song has none. Any channel 1-32 you
give an instrument, a pattern, an effect or a mixer setting is added to the rack automatically
(channel 10 is still the usual home of GM drums, bank 128).
Note effects ("arp" Arpeggiator, "glide" Note Glide) go on channels, before the instrument; daw_effect
add places them first in the chain automatically; the order is the processing order. For a sliding arp
add the Arpeggiator first, then Note Glide (arp gate=100, glide mode=Legato).
Grooves (daw_groove): give a pattern a feel without moving its notes, e.g. "Swing 16 58" on hats, "Head Nod" or
"Laid Back" on drums; the same groove on the parts that should sit together.
Sidechain pumping: add a "sidechain" effect on the trigger (e.g. the kick channel; mute=on for a silent
ghost trigger), note its name "Sidechain #N", then on the ducked channel add a compressor with
params {"sidechain": N, "threshold": -30, "ratio": 8, "attack": 1, "release": 150}.
The user hears the result; you cannot, so describe what you made and ask what to change."""


# ---------------------------------------------------------------- JSON-RPC loop

def reply(id_, result=None, error=None):
    msg = {"jsonrpc": "2.0", "id": id_}
    if error is not None:
        msg["error"] = error
    else:
        msg["result"] = result
    sys.stdout.write(json.dumps(msg) + "\n")
    sys.stdout.flush()


def handle(msg):
    method, id_ = msg.get("method"), msg.get("id")
    if id_ is None:  # notification
        return
    if method == "initialize":
        asked = (msg.get("params") or {}).get("protocolVersion")
        reply(id_, {"protocolVersion": asked if asked in PROTOCOL_VERSIONS else PROTOCOL_VERSIONS[0],
                    "capabilities": {"tools": {}},
                    "serverInfo": {"name": "ds-daw", "version": "1.0.0"},
                    "instructions": INSTRUCTIONS})
    elif method == "ping":
        reply(id_, {})
    elif method == "tools/list":
        reply(id_, {"tools": [{k: v for k, v in t.items() if k != "fn"} for t in TOOLS]})
    elif method == "tools/call":
        p = msg.get("params") or {}
        t = BY_NAME.get(p.get("name"))
        if not t:
            reply(id_, error={"code": -32602, "message": "unknown tool %s" % p.get("name")})
            return
        try:
            result = t["fn"](p.get("arguments") or {})
            reply(id_, {"content": [{"type": "text", "text": json.dumps(result, separators=(",", ":"))}]})
        except (DawError, KeyError, ValueError, TypeError) as e:
            text = "missing argument %s" % e if isinstance(e, KeyError) else str(e)
            reply(id_, {"content": [{"type": "text", "text": "Error: " + text}], "isError": True})
    else:
        reply(id_, error={"code": -32601, "message": "method not found: %s" % method})


def main():
    for line in sys.stdin:
        line = line.strip()
        if not line:
            continue
        try:
            msg = json.loads(line)
        except ValueError:
            continue
        for m in msg if isinstance(msg, list) else [msg]:
            try:
                handle(m)
            except Exception as e:  # never let one bad message kill the server
                if m.get("id") is not None:
                    reply(m["id"], error={"code": -32603, "message": str(e)})


if __name__ == "__main__":
    main()
