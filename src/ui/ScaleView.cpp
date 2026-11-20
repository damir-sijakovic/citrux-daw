#include "ui/ScaleView.h"
#include "AppState.h"
#include "audio/Engine.h"
#include "audio/ScaleFx.h"
#include "ui/Theme.h"
#include <RmlUi/Core/Event.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace daw {
using namespace theme;

namespace {
const char* const kNames[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
constexpr float kLabel = 20; // room for the note names
}

void ScaleView::SetTarget(int chain, int index)
{
    chain_ = chain;
    index_ = index;
    fx_ = dynamic_cast<ScaleFx*>(Audio().Fx(chain, index));
}

ScaleFx* ScaleView::target() const { return fx_ && Audio().Fx(chain_, index_) == fx_ ? fx_ : nullptr; }

bool ScaleView::cellAt(float x, float y, int& col, int& row) const
{
    col = int(std::floor((x - x0_) / cell_));
    row = 11 - int(std::floor((y - y0_) / cell_));
    return col >= 0 && col < 12 && row >= 0 && row < 12;
}

void ScaleView::Tick(double)
{
    ScaleFx* fx = target();
    if (!fx) return;
    std::string sig = std::to_string(fx->lastIn.load()) + "|" + std::to_string(fx->lastOut.load()) + "|";
    for (int i = 0; i < ScaleFx::kCount; ++i) sig += std::to_string(fx->Get(i)) + ",";
    if (sig != sig_) { sig_ = sig; MarkDirty(); }
}

void ScaleView::Draw(NVGcontext* vg, float w, float h)
{
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, screen()); nvgFill(vg);
    ScaleFx* fx = target();
    if (!fx) return;
    cell_ = std::floor(std::min((w - kLabel - 8) / 12, (h - kLabel - 8) / 12));
    x0_ = std::floor(kLabel + (w - kLabel - 12 * cell_) / 2);
    y0_ = 4;
    const int root = std::clamp(int(fx->Get(ScaleFx::kRoot)), 0, 11);
    const int scale = std::clamp(int(fx->Get(ScaleFx::kScale)), 0, int(ScaleFx::kCustom));
    int map[12];
    fx->Mapping(map);
    auto inScale = [&](int pc) { // a custom grid: the notes something plays to
        if (scale != ScaleFx::kCustom) return ScaleFx::InScale(scale, pc);
        for (int m : map)
            if ((m % 12 + 12) % 12 == pc) return true;
        return false;
    };
    const int lastIn = fx->lastIn.load(), lastOut = fx->lastOut.load();
    const int lastCol = lastIn >= 0 ? ((lastIn - root) % 12 + 12) % 12 : -1;
    const int lastRow = lastOut >= 0 ? ((lastOut - root) % 12 + 12) % 12 : -1;
    for (int c = 0; c < 12; ++c)
        for (int r = 0; r < 12; ++r) {
            const float x = x0_ + float(c) * cell_, y = y0_ + float(11 - r) * cell_;
            const bool on = (map[c] % 12 + 12) % 12 == r;
            NVGcolor fill = on ? rgb(255, 180, 0) : !inScale(r) || !inScale(c) ? rgb(36, 41, 45) : rgb(78, 86, 92);
            if (!on && !inScale(r) && !inScale(c)) fill = rgb(28, 32, 35);
            nvgBeginPath(vg); nvgRect(vg, x + 1, y + 1, cell_ - 2, cell_ - 2); nvgFillColor(vg, fill); nvgFill(vg);
            if (c == lastCol && r == lastRow) {
                nvgBeginPath(vg); nvgRect(vg, x + 1.5f, y + 1.5f, cell_ - 3, cell_ - 3);
                nvgStrokeColor(vg, rgb(255, 255, 255)); nvgStrokeWidth(vg, 1.5f); nvgStroke(vg);
            }
        }
    // note names: played (bottom), played as (left)
    nvgFontFace(vg, kMonoFont);
    nvgFontSize(vg, std::min(10.f, cell_ * .7f));
    nvgFillColor(vg, text3());
    for (int i = 0; i < 12; ++i) {
        const char* n = kNames[(root + i) % 12];
        nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_TOP);
        nvgText(vg, x0_ + (float(i) + .5f) * cell_, y0_ + 12 * cell_ + 3, n, nullptr);
        nvgTextAlign(vg, NVG_ALIGN_RIGHT | NVG_ALIGN_MIDDLE);
        nvgText(vg, x0_ - 4, y0_ + (11.5f - float(i)) * cell_, n, nullptr);
    }
}

void ScaleView::ProcessDefaultAction(Rml::Event& e)
{
    NvgView::ProcessDefaultAction(e);
    ScaleFx* fx = target();
    if (!fx) return;
    const bool press = e.GetId() == Rml::EventId::Mousedown && e.GetParameter<int>("button", 0) == 0;
    if (!press && e.GetId() != Rml::EventId::Drag) return;
    const Rml::Vector2f m = LocalMouse(e);
    int col, row;
    if (!cellAt(m.x, m.y, col, row)) return;
    fx->SetMap(col, row);
    State().touch();
    MarkDirty();
}

} // namespace daw
