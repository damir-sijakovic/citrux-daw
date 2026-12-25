#pragma once
#include <RmlUi/Core/EventListener.h>
#include <string>
#include <vector>

namespace Rml { class ElementDocument; }

namespace daw {

// Groove window (piano roll menu: Groove..., or the toolbar's ⋯ next to Groove): the piano roll
// pattern's groove (a .groove file: steps of timing and velocity) and how much of it plays: base
// grid, quantize, timing, random, velocity; the global amount for every pattern. Extract makes a
// groove from the pattern's notes, From MIDI from a MIDI file; Commit writes it into the notes.
class GroovePanel : public Rml::EventListener {
public:
    enum { kBase, kQuantize, kTiming, kRandom, kVelocity, kAmount, kCount };

    void Attach(Rml::ElementDocument* doc);
    void Update(); // once per frame
    void ProcessEvent(Rml::Event& event) override;

    static const std::vector<std::pair<const char*, double>>& Bases(); // label, beats a step

private:
    void refresh(bool sliders);
    float get(int i) const; // from the pattern (or the song: the amount)
    void set(int i, float v);

    Rml::ElementDocument* doc_ = nullptr;
    std::vector<std::string> shown_;
    std::string info_, listSig_;
    bool syncing_ = false;
};

} // namespace daw
