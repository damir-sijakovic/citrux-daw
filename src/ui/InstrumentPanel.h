#pragma once
#include "Presets.h"
#include "audio/Dx7.h"
#include "audio/WtSynth.h"
#include "audio/OneSynth.h"
#include <RmlUi/Core/EventListener.h>
#include <string>
#include <vector>

namespace Rml { class Element; class ElementDocument; }

namespace daw {

// Instrument window, always for the selected channel: the settings of its instrument, the
// SoundFont preset, or the sample file, its waveform and the sampler options.
class InstrumentPanel : public Rml::EventListener {
public:
    void Attach(Rml::ElementDocument* doc);
    void Update(); // once per frame
    void ProcessEvent(Rml::Event& event) override;

private:
    void fillPresets(int ch);
    void refreshSf(bool sliders);   // the SoundFont file, presets and envelope rows of the selected channel
    void stepParam(const std::string& name, int dir, bool fine);
    void refreshHex(bool sliders); // HexWave rows of the selected channel
    void refreshWt(bool sliders);  // wavetable synth rows of the selected channel
    void refreshWt2(bool sliders); // Wavetable 2: its rows (by tab), the tables listed, the bars (a drawn table)
    void refreshDexed(bool sliders);
    void refreshDexedVoice(bool sliders); // the voice editor tabs (Algo, Op, LFO, Pitch)
    void showDexedTab();
    void showTab(const std::string& group, int n); // a tab row: <group>-t<n> shown, its button <group>-tb<n> lit
    void refreshMono(bool sliders);
    // the preset header (Mono: 0, Wavetable 2: 1, HexWave: 2, Guitar: 3, Effect: 4): name, < >, load / save, the bank and preset lists
    void fillPresetBanks(int w);
    void fillPresetPatches(int w, int bank);
    void syncPresetHead(int w);
    void stepPreset(int dir);
    void refreshString(bool sliders);
    void refreshGuitar(bool sliders);
    void refreshPad(bool sliders);
    void refreshOne(bool sliders); // One: its rows (by tab), the patch's name, the effect knobs' names
    void stepSy1(int dir);         // One: the previous / next .sy1 in the patch's folder
    void fillSy1Patches(int bank); // One: the bank's patches into the Patch list
    void refreshSquee(bool sliders);  // Squee: its rows (by tab), the program's name, the bank and program lists
    void fillSqueeBanks();            // Squee: the .syx files in Documents/citrux-files/squee (and the loaded one)
    void fillSqueePrograms(int bank); // Squee: a bank's programs into the Program list
    void stepSquee(int dir);          // Squee: the previous / next program, on into the neighbouring bank
    void refreshAcid(bool sliders);
    void refreshOld(bool sliders);
    void refreshNoise(bool sliders);
    void refreshChip(bool sliders);
    void refreshSlicer(bool sliders);
    void refreshDrum(bool sliders); // Drum Synth: pads, the selected pad's rows
    void refreshDSamp(bool sliders); // Drum Sampler: the selected pad's rows, its sample's name
    void refreshVocal(bool sliders); // Vocal: the voice list, its rows
    void refreshGranular(bool sliders); // Granular: its rows, the sample's name
    void refreshAdditive(bool sliders); // Additive: its rows (the partials: the bars view)
    void refreshSpectral(bool sliders); // Spectral: its rows, the paint tool (the picture: the canvas)
    void fillDexedVoices(int bank);
    void fillDexedBanks(int select);             // FM: the banks into the Bank list, one selected (its voices listed)
    void loadDexedVoice(int bank, int k);        // FM: a bank's voice onto the selected channel
    void stepDexed(int dir);                     // FM: the previous / next voice, on into the neighbouring bank
    void openDexedFile(const std::string& path); // FM: a .syx listed (if new), its first voice played
    // text: the readout instead of FormatParam's (One: the engine's own units)
    void syncRow(const ParamInfo& p, const std::string& prefix, int i, float v, std::string& shown, bool sliders, const std::string* text = nullptr);

    Rml::ElementDocument* doc_ = nullptr;
    int lastSfRev_ = -1;
    std::string presetsFor_ = "\x01", sfFileShown_ = "\x01";
    std::vector<std::string> sfFiles_; // resources/soundfonts/*.sf2 and files chosen elsewhere
    std::vector<std::string> sfShown_;
    int sfChannel_ = -1;
    std::string sig_, presetValue_;
    bool syncing_ = false;
    std::vector<std::string> hexShown_;
    int hexChannel_ = -1;
    bool dexedBankPicked_ = false; // the user chose a bank: stay on it (not the loaded voice's bank)
    std::vector<Dx7Bank> dx7Banks_; // resources/dx7 and ~/Documents/citrux-files/dx7: *.syx
    std::vector<WavetableInfo> wtTables_;
    std::vector<std::string> wtShown_;
    std::string wtTableShown_[2] = {"\x01", "\x01"};
    std::vector<WavetableInfo> w2Tables_;           // Wavetable 2's table lists (the built-ins, the files, the ones met since)
    std::vector<std::string> w2Shown_;
    std::string w2TableShown_[3] = {"\x01", "\x01", "\x01"};
    int w2Channel_ = -1;
    int wtChannel_ = -1;
    std::vector<std::string> dexedShown_;
    std::string dexedInfoShown_, dexedVoiceShown_ = "\x01";
    int dexedChannel_ = -1, dexedBank_ = 0;
    int dexedTab_ = 0;                  // 0 Voice, 1 Algorithm, 2 Operator (DexedView::op), 3 LFO, 4 Pitch EG
    std::vector<std::string> dxvShown_; // the voice editor rows shown
    std::string dexedNameShown_ = "\x01";
    int dexedOpShown_ = -1;
    std::vector<std::string> monoShown_, slicerShown_;
    int slicerChannel_ = -1;
    std::string autoSig_; // automated-name marks: for this channel / song revision
    int monoChannel_ = -1;
    struct PresetHead {
        std::vector<PresetBank> banks;
        int bank = -1;                                   // the bank listed
        std::string fileShown = "\x01", nameShown = "\x01";
        int revision = -1;                               // the preset files scanned at (State().presetRevision)
    };
    PresetHead ph_[5]; // Mono, Wavetable 2, HexWave, Guitar, Effect
    std::vector<std::string> guitarShown_, padShown_;
    int padChannel_ = -1;
    int guitarChannel_ = -1;
    std::vector<std::string> oneShown_;
    std::string oneNameShown_ = "\x01", oneKnobsShown_ = "\x01";
    int oneChannel_ = -1;
    std::vector<Sy1Bank> sy1Banks_; // resources/sy1, Documents/citrux-files/sy1
    int sy1Bank_ = -1;              // the bank listed
    std::string sy1FileShown_ = "\x01";
    std::vector<std::string> sqShown_;
    std::string sqNameShown_ = "\x01", sqSelShown_ = "\x01";
    int squeeChannel_ = -1;
    std::vector<std::string> squeeBanks_;         // .syx paths
    std::vector<std::string> squeeProgs_;         // the listed bank's program names
    int squeeBank_ = -1;                          // the bank listed
    std::vector<std::string> stringShown_, acidShown_, oldShown_, ngenShown_, chipShown_;
    int stringChannel_ = -1, acidChannel_ = -1, oldChannel_ = -1, ngenChannel_ = -1, chipChannel_ = -1;
    std::vector<std::string> drumShown_, dsampShown_;
    int dsampChannel_ = -1, dsampShownPad_ = -1;
    std::vector<std::string> vocalShown_, granShown_;
    int granChannel_ = -1;
    std::vector<std::string> addShown_;
    int addChannel_ = -1;
    std::vector<std::string> spcShown_;
    int spcChannel_ = -1;
    int vocalChannel_ = -1;
    std::string vocalSig_; // the voice list as shown
    std::string drumSig_, drumAutoSig_;
    int drumChannel_ = -1, drumShownPad_ = -1, drumHeld_ = -1; // drumHeld_: the key a pad mousedown plays
};

} // namespace daw
