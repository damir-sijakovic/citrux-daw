#pragma once
// Automation targets: which parameter a lane (Song::automation) moves.
//   vol:<chain>           volume (fader position)      chain: 1..32 channel, 0 master, bN send bus N
//   pan:<chain>           pan
//   send:<ch>:<bus>       a channel's send to bus 1..4
//   fx:<chain>:<n>:<type>:<p>  parameter p of effect n (1-based, in chain order) of that type
//   mono|wt|hex|fm|sfenv|slicer:<ch>:<p>  a synth / SoundFont envelope / Slicer parameter p
// Values are slider positions 0..1; the parameter's range and curve (log for Hz, ms) apply.
#include "audio/Engine.h"
#include <string>
#include <utility>
#include <vector>

namespace daw {

struct AutoTarget {
    bool valid = false;
    std::string label;  // "CH 03 Mono · Cutoff"
    ParamInfo info{};   // the parameter (volume / pan / send: a 0..1 stand-in)
};

AutoTarget DescribeAutoTarget(const std::string& target);
bool ResolveAutoTarget(const std::string& target, SeqLane& out); // for the sequencer
float AutoTargetValue(const std::string& target);                // its slider position now
std::string FormatAutoValue(const std::string& target, float norm); // "-6.0 dB", "1.2 kHz"...
bool AutoValueFromUnits(const std::string& target, double units, float& norm); // dB / Hz / % -> 0..1
// what can be automated on a chain (channel 0..31, kMasterFx, kBusFx + b): (target, short label)
std::vector<std::pair<std::string, std::string>> AutoTargetsFor(int chain);
std::string AutoChainToken(int chain); // "3", "0", "b1"
bool IsAutomated(const std::string& target); // a lane (on or off) moves it

// Modulation (ModFx.h): what a modulator on `chain` can move, by type: 0 the instrument, 1 the note
// effects, 2 the effects (the ones already automated or modulated left out; `keep` stays listed)
std::vector<std::pair<std::string, std::string>> ModTargetsFor(int chain, int type, const std::string& keep = "");
std::string ModTargetOf(int chain, int modIndex);  // the target (as automation names it) of that modulator, "" none
int ModTargetType(int chain, const std::string& target); // 0 / 1 / 2 as above
bool IsModulated(const std::string& target);       // a modulator moves it
// point a modulator at a target ("" = none): the old target gets its value back, the new one's is kept
void SetModTarget(int chain, int modIndex, const std::string& target);

} // namespace daw
