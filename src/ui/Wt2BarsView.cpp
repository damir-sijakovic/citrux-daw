#include "ui/Wt2BarsView.h"
#include "AppState.h"
#include "audio/Engine.h"
#include "ui/Theme.h"
#include <RmlUi/Core/Event.h>
#include <algorithm>
#include <cstdio>

namespace daw {
using namespace theme;

namespace {
constexpr int N = kDrawnHarmonics;
constexpr float kLabelH = 12;
} // namespace

int Wt2BarsView::osc() const { return std::clamp(GetAttribute<int>("osc", 0), 0, 2); }

bool Wt2BarsView::Edit(int o, void (*f)(std::vector<int>* sets, int editSet))
{
    const int ch = State().channel;
    if (!Audio().IsWt2(ch)) return false;
    std::vector<int> sets[2];
    if (!ParseDrawnTableId(Audio().wt2[ch].table[o], sets[0], sets[1])) return false;
    f(sets, EditSet(o));
    std::string err;
    if (!AssignWt2Table(ch, o, DrawnTableId(sets[0], sets[1]), err)) { State().notify(err); return false; }
    return true;
}

void Wt2BarsView::Tick(double dt)
{
    const int ch = State().channel;
    sinceApply_ += dt;
    if (!pending_.empty() && (sinceApply_ > .08 || !painting_) && Audio().IsWt2(ch)) { // the strokes so far: a new table
        std::string err;
        if (!AssignWt2Table(ch, osc(), pending_, err)) State().notify(err);
        pending_.clear();
        sinceApply_ = 0;
    }
    std::string s = std::to_string(ch) + "|" + std::to_string(EditSet(osc())) + "|" + std::to_string(ContentSize().x) + "|" + std::to_string(ContentSize().y);
    if (Audio().IsWt2(ch) && pending_.empty()) {
        const std::string& id = Audio().wt2[ch].table[osc()];
        s += id;
        if (s != sig_ && !ParseDrawnTableId(id, sets_[0], sets_[1])) sets_[0].clear();
    }
    if (s != sig_) { sig_ = s; MarkDirty(); }
}

void Wt2BarsView::Draw(NVGcontext* vg, float w, float h)
{
    nvgBeginPath(vg); nvgRect(vg, 0, 0, w, h); nvgFillColor(vg, screen()); nvgFill(vg);
    if (sets_[0].size() != size_t(N) || sets_[1].size() != size_t(N)) return;
    const int ed = EditSet(osc());
    const float bw = w / N, top = 4, bot = h - kLabelH;
    for (int k = 1; k < 4; ++k) {
        const float y = bot - (bot - top) * float(k) / 4.f;
        nvgBeginPath(vg); nvgMoveTo(vg, 0, y); nvgLineTo(vg, w, y); nvgStrokeColor(vg, rgb(36, 47, 41)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
    }
    nvgFontFace(vg, kMonoFont); nvgFontSize(vg, 9); nvgTextAlign(vg, NVG_ALIGN_CENTER | NVG_ALIGN_BOTTOM);
    char b[8];
    for (int i = 0; i < N; ++i) {
        const float x = bw * float(i) + 1;
        if (const float v = float(sets_[ed][size_t(i)]) / 100.f; v > 0) {
            const float bh = (bot - top) * v;
            nvgBeginPath(vg); nvgRect(vg, x, bot - bh, bw - 2, bh);
            nvgFillPaint(vg, nvgLinearGradient(vg, 0, bot - bh, 0, bot, rgb(143, 208, 255, 230), rgb(60, 110, 150, 230))); nvgFill(vg);
        }
        if (const float o = float(sets_[1 - ed][size_t(i)]) / 100.f; o > 0) { // the other set: an outline
            const float oh = (bot - top) * o;
            nvgBeginPath(vg); nvgRect(vg, x + .5f, bot - oh + .5f, bw - 3, oh - 1);
            nvgStrokeColor(vg, rgb(230, 180, 110, 170)); nvgStrokeWidth(vg, 1); nvgStroke(vg);
        }
        if (i == 0 || (i + 1) % 4 == 0) {
            std::snprintf(b, sizeof b, "%d", i + 1);
            nvgFillColor(vg, text3()); nvgText(vg, x + (bw - 2) / 2, h - 1, b, nullptr);
        }
    }
}

void Wt2BarsView::paint(float x, float y, bool zero)
{
    if (sets_[0].size() != size_t(N) || sets_[1].size() != size_t(N)) return;
    const float w = std::max(1.f, ContentSize().x), h = ContentSize().y;
    const int i = std::clamp(int(x / w * N), 0, N - 1);
    const float top = 4, bot = h - kLabelH;
    const int v = zero ? 0 : int(std::lround(std::clamp((bot - y) / std::max(1.f, bot - top), 0.f, 1.f) * 100.f));
    std::vector<int>& set = sets_[EditSet(osc())];
    if (set[size_t(i)] == v) return;
    set[size_t(i)] = v;
    pending_ = DrawnTableId(sets_[0], sets_[1]);
    MarkDirty();
}

void Wt2BarsView::ProcessDefaultAction(Rml::Event& e)
{
    NvgView::ProcessDefaultAction(e);
    if (!Audio().IsWt2(State().channel)) return;
    const Rml::Vector2f m = LocalMouse(e);
    switch (e.GetId()) {
    case Rml::EventId::Mousedown: {
        const int button = e.GetParameter<int>("button", 0);
        if (button == 1) paint(m.x, m.y, true);
        else if (button == 0) { painting_ = true; paint(m.x, m.y, false); }
        break;
    }
    case Rml::EventId::Drag:
        if (painting_) paint(m.x, m.y, false);
        break;
    case Rml::EventId::Dragend:
    case Rml::EventId::Mouseup:
        painting_ = false;
        break;
    default: break;
    }
}

} // namespace daw
