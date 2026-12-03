#pragma once
#include <RmlUi/Core/EventListener.h>
#include <string>
#include <vector>

namespace Rml { class ElementDocument; }

namespace daw {

// Audio Clips window: one row per Audio Clip (a sample dropped on the playlist): its name (click:
// edit it in the Instrument window: trim, fades, reverse), its volume (wheel, double-click = 0 dB),
// the Mixer channel it plays into ([00] Master or a channel's input, before its effects), mute,
// remove (with its clips on the playlist). Its toolbar: Rec records what plays (the master output, not
// the metronome) until Stop; the take becomes a new Audio Clip, clip_N (the file in
// ~/Documents/citrux-files/samples/recordings).
class ClipsPanel : public Rml::EventListener {
public:
    void Attach(Rml::ElementDocument* doc);
    void Update();
    void ProcessEvent(Rml::Event& event) override;

private:
    void rebuild();

    Rml::ElementDocument* doc_ = nullptr;
    std::string sig_, editSig_;
    std::string shownTime_;
    double blink_ = 0;
    int playCh_ = -1, playKey_ = 60; // the clip being heard (its key), -1: none
    double playEnd_ = 0;              // when it ends by itself (steady clock, seconds)
    double playStart_ = 0;            // when it began
    float savedStart_ = -1, savedEnd_ = -1; // a selection played: the clip's own Start / End, back after
    void stopPlay();
};

} // namespace daw
