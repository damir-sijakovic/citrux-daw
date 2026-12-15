#!/usr/bin/env python3
"""Collects the interface's texts into resources/locale/en.json (English text -> itself).

   python3 tools/locale_extract.py          # (re)writes en.json; other languages are not touched
   python3 tools/locale_extract.py --check  # lists, per language file, the texts it lacks

A translation file has the same keys with translated values; a key it lacks shows in English.
Texts with {name} placeholders are formatted by the program (the placeholder stays as it is).
Sources: the text of assets/ui/main.rml, and in the C++ code: parameter names and their choices,
effect / instrument / sound names, texts put into the interface (rml, SetInnerRML, notify, dialogs).
"""
import json, os, re, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LOCALE = os.path.join(ROOT, "resources", "locale")
UNITS = {"Hz", "kHz", "ms", "s", "%", "st", "dB", "ct", "x", "fr", "bits", "deg", "ticks", ":1", "BPM", "rows"}

texts = set()

def add(t):
    t = t.strip()
    t = re.sub(r"\s+", " ", t)
    if not t or t in UNITS or not re.search(r"[A-Za-z]", t): return
    bare = re.sub(r"\{[a-z]+\}", "", t)  # (TrF's {name} placeholders are part of the text)
    if re.search(r"<[A-Za-z/!]|[{}\\]|::|^#|=|%[0-9.]*[sdfgxu]|^[a-z0-9_]+$|^[a-z]+(:[a-z0-9_]+)+$", bare): return  # markup, code, ids, formats
    if "/" in t and " " not in t and not re.match(r"^\d+/\d+", t): return  # paths
    if re.match(r"^[a-z][a-z0-9]*(-[a-z0-9]+)+$", t): return              # element ids (fx-status)
    if re.match(r"^[A-G](#|b)?-?\d$", t) or re.match(r"^[A-Za-z@{]{1,2}:?$", t) and t not in ("Ya", "Oh", "Eh", "Uh", "La", "Da", "Ba", "Ma", "Ha", "OK", "On", "FX"):
        return                                                             # note names, phonemes, single letters
    if re.fullmatch(r"[.xX]{4,}", t): return                                # step patterns (Drum Circle presets)
    toks = t.split()
    if len(toks) >= 4 and all(re.fullmatch(r"[A-G]#?\^?[udas]*|-|~", x) for x in toks): return  # Pattern preset lines
    if t[0] in ',"]' or t.endswith('"'): return                             # code, pieces around a quoted name
    if re.match(r"^\d\d [A-G=-]", t) or re.fullmatch(r"[A-G][#^-]", t): return  # Tracker preset rows, note names
    if re.fullmatch(r"[a-z]+:", t) or "@" in t: return                      # id prefixes, addresses
    if re.match(r"^(and|is|version) ", t): return                           # the middle / end of a sentence built in code
    texts.add(t)

# the layout: text between tags
rml = open(os.path.join(ROOT, "assets", "ui", "main.rml"), encoding="utf-8").read()
rml = re.sub(r"<!--.*?-->", "", rml, flags=re.S)
rml = re.sub(r"<(style|script)[^>]*>.*?</\1>", "", rml, flags=re.S)
for m in re.finditer(r">([^<>]+)<", rml):
    add(m.group(1).replace("&amp;", "&"))

LIT = re.compile(r'"((?:[^"\\]|\\.)*)"')
def literals(line):
    return [m.group(1).encode().decode("unicode_escape", errors="ignore") for m in LIT.finditer(line)]

def markup_text(s):  # the text parts of an rml fragment in a literal
    for part in re.split(r"<[^>]*>|<[^>]*$|^[^<]*>", s):
        add(part)

for base, _, files in os.walk(os.path.join(ROOT, "src")):
    for f in files:
        if not f.endswith((".cpp", ".h")): continue
        for line in open(os.path.join(base, f), encoding="utf-8", errors="ignore"):
            code = line.split("//")[0] if '"' not in line.split("//")[0][-1:] else line
            lits = literals(code)
            if not lits: continue
            if re.search(r"K::(Linear|Log|Choice|Toggle|ChannelRef|SidechainRef)|Kind::(Linear|Log|Choice|Toggle)", code):
                for t in lits: add(t)               # a parameter: its name, choices
            elif re.search(r"\{\"[a-z0-9]+\", \"[^\"]+\", \"[^\"]+\", &", code):
                add(lits[1])                        # EffectTypes: {"id", "Name", "info", &make}
            elif re.search(r"\bTrF?\(|SetInnerRML|rml \+=|rml =|notify\(|\.Ask\(|->Add\(|\bset\(\"|setText\(|kSounds|kSec\[|kTypes\[|\{\"[A-Z][^\"]*\", |std::vector<const char\*> k[A-Z]\w* = \{", code):
                for t in lits:
                    if "<" in t or ">" in t: markup_text(t)
                    else: add(t)

def write(path, data):
    with open(path, "w", encoding="utf-8") as o:
        json.dump(data, o, ensure_ascii=False, indent=1, sort_keys=True)
        o.write("\n")

if "--check" in sys.argv:
    for f in sorted(os.listdir(LOCALE)):
        if not f.endswith(".json") or f == "en.json": continue
        have = json.load(open(os.path.join(LOCALE, f), encoding="utf-8"))
        miss = sorted(t for t in texts if t not in have)
        print(f"{f}: {len(have)} texts, {len(miss)} missing")
        for t in miss: print("   ", t)
    sys.exit(0)

os.makedirs(LOCALE, exist_ok=True)
en = {"_language": "English"}
en.update({t: t for t in texts})
write(os.path.join(LOCALE, "en.json"), en)
print(f"en.json: {len(texts)} texts")
