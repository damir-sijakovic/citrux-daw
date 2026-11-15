#pragma once
#include "Song.h"
#include "ui/NvgView.h"
#include <map>
#include <memory>
#include <vector>

namespace daw {

// Arrangement view: ruler, track headers, lanes with pattern/audio clips.
class PlaylistView : public NvgView {
public:
    explicit PlaylistView(const Rml::String& tag) : NvgView(tag) {}

    void Zoom(float factor, float anchorX = -1); // anchorX in view px, -1 = center
    // the track and (snapped) beat under a window position; false outside the lanes
    bool CellAt(float windowX, float windowY, int& track, double& beat);

protected:
    void Draw(NVGcontext* vg, float w, float h) override;
    void Tick(double dt) override;
    void ProcessDefaultAction(Rml::Event& event) override;

private:
    static constexpr float kHeadW = 130, kRulerH = 22, kTrackH = 44, kScrollW = 10;

    struct Rect { float x, y, w, h; bool hit(Rml::Vector2f p) const { return p.x >= x && p.x < x + w && p.y >= y && p.y < y + h; } };
    struct Layout { Rect ruler, heads, lanes, vscroll, hscroll; };
    Layout layout() const;
    float contentW() const;
    float contentH() const;
    void clampScroll();
    double beatAt(float x) const;
    int trackAt(float y) const;
    int clipAt(Rml::Vector2f p) const; // clip id or 0
    double snapped(double beat, bool floor) const;

    void drawRuler(NVGcontext* vg, const Rect& r);
    void drawHeads(NVGcontext* vg, const Rect& r);
    void drawLanes(NVGcontext* vg, const Rect& r);
    void drawClip(NVGcontext* vg, const Clip& c, float x, float y, float w, float h);
    void drawScrollbars(NVGcontext* vg, const Layout& L);

    void onPress(Rml::Vector2f p, int button);
    void onDrag(Rml::Vector2f p);
    void onRelease();

    float ppb_ = 16;      // pixels per beat
    float scrollX_ = 0, scrollY_ = 0;
    int selectedClip_ = 0;

    enum class Mode { None, MoveClip, ResizeClip, Ruler, LoopStart, LoopEnd, HScroll, VScroll, Erase };
    Mode mode_ = Mode::None;
    int dragClip_ = 0;
    double dragStart0_ = 0, dragLen0_ = 0;
    int dragTrack0_ = 0;
    Rml::Vector2f dragM0_;
    float dragScroll0_ = 0;

    // audio clips: min / max per 256 frames of each sample, made once
    struct Peaks { std::shared_ptr<const struct SampleData> sample; std::vector<float> lo, hi; };
    const Peaks& peaks(const std::shared_ptr<const SampleData>& s);
    std::map<const SampleData*, Peaks> peaks_;
    void drawWave(NVGcontext* vg, const Clip& c, const Pattern& p, float x, float y, float w, float h);

    double lastPos_ = -1;
    int lastRev_ = -1;
};

} // namespace daw
