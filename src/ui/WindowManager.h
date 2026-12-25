#pragma once
#include "audio/RecorderFx.h"
#include <RmlUi/Core/EventListener.h>
#include <RmlUi/Core/Input.h>
#include <RmlUi/Core/Types.h>
#include <map>
#include <mutex>
#include <string>

namespace Rml { class Element; class ElementDocument; }

namespace daw {

class PianoRollView;
class PlaylistView;

// Top bar (transport, SoundFont, channel, MIDI, status), the floating windows and
// the toolbars of the playlist / piano roll / keyboard windows.
class WindowManager : public Rml::EventListener {
public:
    void Attach(Rml::ElementDocument* doc);
    void Update(double dt); // once per frame
    void ProcessEvent(Rml::Event& event) override;

    // Global shortcuts; returns true if handled.
    bool OnKey(Rml::Input::KeyIdentifier key, int modifiers);

    void ToggleWindow(const std::string& id);
    void ShowWindow(const std::string& id, bool show);
    void ToggleSidebar();
    void SelectChannel(int ch); // ch < 0 selects the master ("00")
    void StepChannel(int delta);
    void SetOctave(int oct);
    void OpenSoundFontDialog(); // async zenity file chooser
    void OpenSongDialog();
    void SaveSongDialog();
    void ExportWavDialog();
    void SaveSong();            // to the current file, or ask for one
    void AskQuit();             // the window's close button: "save changes?" / "close?"

    void TogglePlay();
    void Stop();
    void ToggleRecord();
    void SetSongMode(bool song);
    void ShowMenu(bool show);

private:
    struct Win {
        Rml::Element* el = nullptr;
        float x = 0, y = 0, w = 0, h = 0; // dp, relative to the workspace
        float minW = 300, minH = 180;
        bool shown = false;
        float rx = 0, ry = 0, rw = 0, rh = 0;
        bool maximized = false;
    };
    void applyRect(Win& w);
    void focus(Win& w);
    Win* winFor(Rml::Element* el);
    float dp() const;
    void setText(const char* id, const std::string& text);
    void syncSelects();
    void drainRecording(bool flush);
    void fileDialog(const std::string& kind, const std::string& zenityArgs);
    void openSongFile();
    std::string songName() const;
    void clonePattern();
    void deletePattern();
    PianoRollView* pianoRoll();
    PlaylistView* playlist();

    Rml::ElementDocument* doc_ = nullptr;
    Rml::Element* workspace_ = nullptr;
    std::map<std::string, Win> wins_;
    int zTop_ = 10;

    enum class Drag { None, Move, Resize, Tempo } drag_ = Drag::None;
    Win* dragWin_ = nullptr;
    Rml::Vector2f dragM0_;
    float dragA_ = 0, dragB_ = 0;

    std::map<std::string, std::string> shown_; // text cache per element id
    unsigned lastMidi_ = 0;
    double midiFlash_ = 0, statTimer_ = 0;
    bool hold_ = false;

    // sequence / selects change detection
    int pubRev_ = -1, pubPattern_ = -1;
    bool pubMode_ = true;
    int fxFileChain_ = -1, fxFileIndex_ = -1; // the effect a file dialog is for
    int shownSongMode_ = -1; // the mode the Patt / Song button shows (-1: not yet)
    void showSongMode();
    double pubBpm_ = -1;
    std::string patSig_, chSig_;
    std::string grooveSig_;
    bool syncingGroove_ = false;
    bool wasPlaying_ = false;
    std::map<int, std::pair<double, int>> recPending_; // key -> (start beat, velocity)

    std::mutex dialogMutex_;
    std::string dialogResult_, dialogKind_;
    bool dialogFinished_ = false; // the file dialog closed (result may be empty: cancelled)
    bool closeAfterSave_ = false; // "Save" in the close dialog on an untitled song
    std::string exportPath_;      // an export to do once "EXPORTING" has been drawn
    std::string kbSig_;           // the Keyboard window's target dropdown (rebuilt when the channels change)
    bool recDrag_ = false;        // the recorder's file icon being dragged
    double uiTime_ = 0;           // seconds (the Rec button's blink)
    int dumpMinutes_ = 5; // the play history dialog's last answer
    float recX_ = 0, recY_ = 0;   // the drag's last mouse position
    std::string recSig_;          // its buttons as shown
    void dropRecording();         // the recording onto the piano roll (where the mouse is)
    void dropNoteFx();            // a Recorder's or Player's notes onto the piano roll (or a Player)
    // notes (beats from 0, on / off pairs) into the pattern shown, at the drop point (starts on a
    // `quant` grid when > 0)
    void dropNotes(const std::vector<RecorderFx::RecNote>& ev, double quant);
    void setAboutVersion();       // the About box: version 0.<build time>
    bool kbSync_ = false;
    int exportWait_ = 0;
    bool dialogOpen_ = false;
};

} // namespace daw
