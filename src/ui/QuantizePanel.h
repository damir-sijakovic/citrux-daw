#pragma once
#include <RmlUi/Core/EventListener.h>
#include <string>
#include <vector>

namespace Rml { class ElementDocument; }

namespace daw {

class PianoRollView;
struct QuantizeSettings;

// Quantize window (piano roll menu: Tools > Quantize): grid (straight, triplet, dotted), start
// and end with their strengths, sensitivity, swing, and scale quantization. Apply works on the
// piano roll's selection, or on all notes of the pattern; Undo restores the notes before it.
class QuantizePanel : public Rml::EventListener {
public:
    enum { kGrid, kStart, kStartStrength, kSensitivity, kEnd, kEndStrength, kSwing, kScale, kRoot, kDir, kCount };

    void Attach(Rml::ElementDocument* doc);
    void Update(); // once per frame
    void ProcessEvent(Rml::Event& event) override;

private:
    PianoRollView* pianoRoll() const;
    QuantizeSettings settings() const;
    void refresh(bool sliders);
    void set(int i, float v);

    Rml::ElementDocument* doc_ = nullptr;
    std::vector<float> v_;
    std::vector<std::string> shown_;
    std::string info_;
    bool syncing_ = false;
};

} // namespace daw
