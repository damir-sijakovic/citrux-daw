#pragma once
#include "audio/Engine.h"
#include "ui/NvgView.h"
#include <string>
#include <vector>

namespace daw {

struct Strip;

// Mixer: one strip per rack channel in use (its own output) + the master bus.
// Header click selects the channel (middle click: its Instrument window); drag fader / pan knob;
// double-click resets.
class MixerView : public NvgView {
public:
    explicit MixerView(const Rml::String& tag) : NvgView(tag) {}

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;
    void ProcessDefaultAction(Rml::Event& event) override;

private:
    struct Rect {
        float x = 0, y = 0, w = 0, h = 0;
        bool hit(Rml::Vector2f p) const { return p.x >= x && p.x < x + w && p.y >= y && p.y < y + h; }
    };
    struct StripLayout { Rect all, head, knob, sendArea, pre, send[kMaxBuses], sendNum[kMaxBuses], mute, solo, fader, meter, readout; };
    static constexpr int kMaster = kChannels;   // strip index of the master bus
    static constexpr int kBus0 = kChannels + 1; // strip index of send bus 0 (kBus0 + b)
    static constexpr int kStrips = kBus0 + kMaxBuses;

    StripLayout layout(int i) const;
    float stripWidth() const;
    float rightWidth() const; // the master and the send buses (fixed on the right)
    static bool isBus(int i) { return i >= kBus0 && i < kStrips; }
    void clampScroll();
    Strip& strip(int i);
    int hitStrip(Rml::Vector2f p) const;
    static int sendAt(const StripLayout& L, Rml::Vector2f p); // the bus whose send row is at p, -1 = none
    float faderPosAt(const StripLayout& L, float y) const;

    void drawStrip(NVGcontext* vg, int i);
    void refreshVisible();

    std::vector<int> visible_;      // channels shown, in order
    int pos_[kChannels] = {};       // strip position of a channel (-1 = hidden)
    float scrollX_ = 0;
    enum class Mode { None, Fader, Knob, Send } mode_ = Mode::None;
    int dragStrip_ = -1, dragSend_ = -1;
    float dragY0_ = 0, dragV0_ = 0;

    // change detection
    float shownPeak_[kStrips][2] = {};
    unsigned lastNotes_[kChannels] = {};
    double flash_[kChannels] = {};
    std::string lastSig_;
};

} // namespace daw
