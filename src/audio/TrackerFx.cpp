#include "audio/TrackerFx.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace daw {

namespace {

std::vector<const char*> rowNames(const char* fmt)
{
    static std::vector<std::string> s[2];
    std::vector<std::string>& v = s[fmt[0] == 'F'];
    if (v.empty())
        for (int i = 0; i < TrackerFx::kMaxRows; ++i) {
            char b[16];
            std::snprintf(b, sizeof b, fmt, i);
            v.push_back(b);
        }
    std::vector<const char*> out;
    for (const auto& x : v) out.push_back(x.c_str());
    return out;
}

float encodeA(const TrackerFx::Row& r) { return float(std::clamp(r.note, 0, 129) + 130 * (std::clamp(r.vol, -1, 64) + 1)); }
float encodeB(const TrackerFx::Row& r) { return float(std::clamp(r.cmd, 0, 15) * 256 + std::clamp(r.prm, 0, 255)); }

int hexOf(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }

// Rows written as text, for the presets: "row note vol fx" each, separated by '|' (the rest empty):
//   note C-4 / C#4 / === (off) / --- ; vol 00-40 hex or -- ; fx 3 hex digits or ...
std::vector<std::pair<int, float>> rows(const char* text, int count, std::vector<std::pair<int, float>> extra = {})
{
    std::vector<std::pair<int, float>> v = {{TrackerFx::kRows, float(count)}};
    for (auto& e : extra) v.push_back(e);
    TrackerFx::Row rs[TrackerFx::kMaxRows];
    std::string t(text);
    size_t p = 0;
    while (p < t.size()) {
        size_t q = t.find('|', p);
        if (q == std::string::npos) q = t.size();
        char idx[8] = {}, note[8] = {}, vol[8] = {}, fx[8] = {};
        if (std::sscanf(t.substr(p, q - p).c_str(), "%7s %7s %7s %7s", idx, note, vol, fx) == 4) {
            const int i = std::atoi(idx);
            if (i >= 0 && i < TrackerFx::kMaxRows) {
                TrackerFx::Row& r = rs[i];
                if (note[0] == '=') r.note = TrackerFx::kOff;
                else if (note[0] != '-') {
                    int n = std::string("C D EF G A B").find(note[0]);
                    if (note[1] == '#') ++n;
                    r.note = 1 + std::clamp(12 * (note[2] - '0' + 1) + n, 0, 127);
                }
                if (vol[0] != '-') r.vol = std::min(64, hexOf(vol[0]) * 16 + hexOf(vol[1]));
                if (fx[0] != '.') { r.cmd = hexOf(fx[0]); r.prm = hexOf(fx[1]) * 16 + hexOf(fx[2]); }
            }
        }
        p = q + 1;
    }
    for (int i = 0; i < TrackerFx::kMaxRows; ++i) {
        v.push_back({TrackerFx::kFirstRow + i, encodeA(rs[i])});
        v.push_back({TrackerFx::kFirstFx + i, encodeB(rs[i])});
    }
    return v;
}

} // namespace

TrackerFx::TrackerFx()
{
    ResetParams();
    NotesReset();
}

const std::vector<ParamInfo>& TrackerFx::Params() const
{
    using K = ParamInfo::Kind;
    static const std::vector<ParamInfo> ps = [] {
        std::vector<ParamInfo> v = {
            {"Rows", K::Linear, 1, kMaxRows, 32, ""},
            {"Speed", K::Linear, 1, 31, 6, "ticks"},
            {"Velocity", K::Linear, 1, 127, 100, ""},
            {"Mode", K::Choice, 0, 1, 0, "", {"Transpose", "Fixed"}},
            {"Latch", K::Toggle, 0, 1, 0},
            {"Loop", K::Toggle, 0, 1, 1},
        };
        v[kRows].inView = v[kSpeed].inView = true; // the view's - / + buttons
        const auto a = rowNames("Row %02d"), b = rowNames("FX %02d");
        for (int i = 0; i < kMaxRows; ++i) {
            ParamInfo p{a[size_t(i)], K::Linear, 0, 130 * 66, encodeA(Row{}), ""};
            p.inView = true;
            v.push_back(p);
        }
        for (int i = 0; i < kMaxRows; ++i) {
            ParamInfo p{b[size_t(i)], K::Linear, 0, 4095, 0, ""};
            p.inView = true;
            v.push_back(p);
        }
        return v;
    }();
    return ps;
}

const std::vector<FxPreset>& TrackerFx::Presets() const
{
    static const std::vector<FxPreset> pr = {
        {"Init (empty)", rows("", 32)},
        {"Minor chord arpeggio", rows("00 C-4 40 037|01 --- -- 037|02 --- -- 037|03 --- -- 037|04 --- -- 037|05 --- -- 037|06 --- -- 037|07 --- -- 037|"
                                      "08 --- -- 037|09 --- -- 037|10 --- -- 037|11 --- -- 037|12 --- -- 037|13 --- -- 037|14 --- -- 037|15 --- -- 037", 16)},
        {"Major chord arpeggio", rows("00 C-4 40 047|01 --- -- 047|02 --- -- 047|03 --- -- 047|04 --- -- 047|05 --- -- 047|06 --- -- 047|07 --- -- 047|"
                                      "08 --- -- 047|09 --- -- 047|10 --- -- 047|11 --- -- 047|12 --- -- 047|13 --- -- 047|14 --- -- 047|15 --- -- 047", 16)},
        {"Slide bass", rows("00 C-3 40 ...|02 C-3 28 ...|03 === -- ...|04 D#3 40 ...|06 G-3 -- 310|07 --- -- 300|08 C-3 40 ...|"
                            "10 A#2 30 ...|12 C-4 40 ...|13 --- -- 210|14 === -- ...", 16)},
        {"Vibrato lead", rows("00 C-5 40 ...|02 --- -- 446|03 --- -- 400|04 --- -- 400|05 --- -- 400|06 --- -- 400|07 === -- ...|"
                              "08 D#5 40 ...|10 --- -- 446|11 --- -- 400|12 --- -- 400|13 --- -- 400|14 G-4 38 ...|15 --- -- 448", 16)},
        {"Stutter (retrigger)", rows("00 C-4 40 E93|01 --- -- E93|02 --- -- E93|03 === -- ...|04 C-4 30 E92|05 --- -- E92|06 G-4 40 E91|07 === -- ...", 8)},
        {"Pitch dive (laser)", rows("00 C-6 40 230|01 --- -- 230|02 --- -- 230|03 --- -- 230|04 === -- ...", 8)},
        {"Swing (note delay)", rows("00 C-4 40 ...|01 === -- ...|02 C-4 28 ED3|03 === -- ...|04 G-3 40 ...|05 === -- ...|06 A#3 28 ED3|07 === -- ...", 8)},
        {"Echo", rows("00 C-4 40 ...|01 === -- ...|03 C-4 20 ...|04 === -- ...|06 C-4 0C EC2|08 G-4 40 ...|09 === -- ...|11 G-4 20 ...|12 === -- ...|14 G-4 0C EC2", 16)},
        {"Fixed: minor bassline", rows("00 C-2 40 ...|02 C-3 30 EC3|04 D#2 40 ...|06 C-2 40 ...|08 G-2 40 ...|10 A#2 30 EC3|12 G-2 40 ...|14 F-2 -- 308", 16,
                                       {{kMode, kFixed}})},
    };
    return pr;
}

std::string TrackerFx::Status() const
{
    const int p = playing.load();
    std::string s = int(Get(kMode)) == kFixed ? "Fixed" : "Transpose";
    char b[48];
    if (p >= 0) std::snprintf(b, sizeof b, "  row %02d/%02d", p, Rows());
    else std::snprintf(b, sizeof b, "  %d rows", Rows());
    return s + b;
}

TrackerFx::Row TrackerFx::GetRow(int i) const
{
    Row r;
    if (i < 0 || i >= kMaxRows) return r;
    const int a = std::clamp(int(std::lround(Get(kFirstRow + i))), 0, 130 * 66 - 1);
    r.note = a % 130;
    r.vol = a / 130 - 1;
    const int b = std::clamp(int(std::lround(Get(kFirstFx + i))), 0, 4095);
    r.cmd = b / 256;
    r.prm = b % 256;
    return r;
}

void TrackerFx::SetRow(int i, const Row& r)
{
    if (i < 0 || i >= kMaxRows) return;
    Set(kFirstRow + i, encodeA(r));
    Set(kFirstFx + i, encodeB(r));
}

void TrackerFx::Clear()
{
    for (int i = 0; i < kMaxRows; ++i) SetRow(i, Row{});
}

void TrackerFx::InsertRow(int at)
{
    for (int i = kMaxRows - 1; i > at; --i) SetRow(i, GetRow(i - 1));
    SetRow(at, Row{});
}

void TrackerFx::DeleteRow(int at)
{
    for (int i = at; i < kMaxRows - 1; ++i) SetRow(i, GetRow(i + 1));
    SetRow(kMaxRows - 1, Row{});
}

void TrackerFx::NotesReset()
{
    down_ = 0;
    running_ = false;
    row_ = tick_ = 0;
    clock_ = 0;
    sounding_ = -1;
    nextRow_ = -1;
    loopStart_ = 0;
    loopLeft_ = -1;
    pitch_ = porta_ = portaSpeed_ = 0;
    vibSpeed_ = vibDepth_ = vibPos_ = 0;
    arp_ = vib_ = 0;
    sent_ = 0; // the engine zeroes the bend on a reset
    playing.store(-1);
}

int TrackerFx::keyOf(int note) const
{
    const int key = note - 1;
    return std::clamp(int(Get(kMode)) == kFixed ? key : key + root_ - 60, 0, 127);
}

void TrackerFx::sendBend(NoteBuf& out)
{
    const float b = std::clamp(pitch_ + arp_ + vib_, -24.f, 24.f);
    if (std::fabs(b - sent_) < 1e-4f) return;
    NoteEv e;
    e.bend = true;
    e.semis = b;
    out.push(e);
    sent_ = b;
}

void TrackerFx::noteOff(NoteBuf& out)
{
    if (sounding_ >= 0) out.push({false, sounding_, 0});
    sounding_ = -1;
}

void TrackerFx::stop(NoteBuf& out)
{
    noteOff(out);
    running_ = false;
    pitch_ = arp_ = vib_ = 0;
    sendBend(out);
    playing.store(-1);
}

// the row's note: a new one (the bend back to 0 first), note off, or a slide to it (3xx)
void TrackerFx::trigger(NoteBuf& out, const Row& r)
{
    if (r.note == kOff) { noteOff(out); return; }
    if (r.note == kEmpty) return;
    const int key = keyOf(r.note);
    if (r.cmd == 3 && sounding_ >= 0) { // slide there, no new attack
        porta_ = float(key - sounding_);
        return;
    }
    noteOff(out);
    pitch_ = arp_ = vib_ = 0;
    porta_ = 0;
    vibPos_ = 0;
    sendBend(out);
    int vel = r.vol >= 0 ? int(std::lround(r.vol * 127 / 64.0)) : int(Get(kVelocity));
    if (r.cmd == 0xC) vel = int(std::lround(std::min(r.prm, 64) * 127 / 64.0));
    if (vel <= 0) return; // volume 00: silence
    vel_ = std::clamp(vel, 1, 127);
    out.push({true, key, vel_});
    sounding_ = key;
}

void TrackerFx::startRow(NoteBuf& out)
{
    const int n = Rows();
    if (row_ >= n) row_ = 0;
    cur_ = GetRow(row_);
    playing.store(row_);
    arp_ = vib_ = 0;
    const int x = cur_.prm >> 4, y = cur_.prm & 15;
    switch (cur_.cmd) {
    case 3: if (cur_.prm) portaSpeed_ = cur_.prm / 16.f; break;
    case 4: if (x) vibSpeed_ = x; if (y) vibDepth_ = y; break;
    case 0xB: nextRow_ = std::min(cur_.prm, n - 1); break;
    case 0xD: nextRow_ = std::min(cur_.prm, n - 1); break;
    case 0xF: if (cur_.prm > 0 && cur_.prm < 0x20) speed_ = cur_.prm; break;
    case 0xE:
        if (x == 1) pitch_ += y / 16.f;
        else if (x == 2) pitch_ -= y / 16.f;
        else if (x == 6) {
            if (y == 0) loopStart_ = row_;
            else if (loopLeft_ < 0) { loopLeft_ = y - 1; nextRow_ = loopStart_; }
            else if (loopLeft_ > 0) { --loopLeft_; nextRow_ = loopStart_; }
            else loopLeft_ = -1; // done: on
        }
        break;
    default: break;
    }
    const bool delayed = cur_.cmd == 0xE && x == 0xD && y > 0;
    if (!delayed) trigger(out, cur_);
}

// every tick (tick_ 0 = the row's first)
void TrackerFx::tickFx(NoteBuf& out)
{
    const int x = cur_.prm >> 4, y = cur_.prm & 15;
    switch (cur_.cmd) {
    case 0:
        if (cur_.prm) { const int k = tick_ % 3; arp_ = k == 0 ? 0.f : float(k == 1 ? x : y); }
        break;
    case 1: if (tick_ > 0) pitch_ += cur_.prm / 16.f; break;
    case 2: if (tick_ > 0) pitch_ -= cur_.prm / 16.f; break;
    case 3:
        if (tick_ > 0 && portaSpeed_ > 0) {
            if (std::fabs(porta_ - pitch_) <= portaSpeed_) pitch_ = porta_;
            else pitch_ += porta_ > pitch_ ? portaSpeed_ : -portaSpeed_;
        }
        break;
    case 4:
        if (tick_ > 0) vibPos_ = (vibPos_ + vibSpeed_) & 63;
        vib_ = std::sin(float(vibPos_) * 6.2831853f / 64.f) * float(vibDepth_) / 8.f;
        break;
    case 0xE:
        if (x == 9 && y > 0 && tick_ > 0 && tick_ % y == 0 && sounding_ >= 0) { // retrigger
            out.push({false, sounding_, 0});
            out.push({true, sounding_, vel_});
        }
        if (x == 0xC && tick_ == y) noteOff(out);
        if (x == 0xD && tick_ == y) trigger(out, cur_);
        break;
    default: break;
    }
    sendBend(out);
}

void TrackerFx::Notes(const NoteBuf& in, NoteBuf& out, int frames, const FxContext& ctx)
{
    const bool latch = Get(kLatch) >= .5f;
    for (int i = 0; i < in.size(); ++i) {
        const NoteEv& e = in[i];
        if (e.on) { // any key: from row 00 again
            ++down_;
            root_ = e.key;
            noteOff(out);
            running_ = true;
            row_ = tick_ = 0;
            clock_ = 0;
            speed_ = std::clamp(int(Get(kSpeed)), 1, 31);
            nextRow_ = -1;
            loopStart_ = 0;
            loopLeft_ = -1;
            portaSpeed_ = 0;
            vibSpeed_ = vibDepth_ = 0;
        } else {
            down_ = std::max(0, down_ - 1);
            if (down_ == 0 && !latch && running_) stop(out);
        }
    }
    if (!running_) return;
    const double tickLen = std::max(1.0, rate_ * 60.0 / std::max(ctx.bpm, 1.0) / 24); // 1/24 beat
    for (int guard = 0; clock_ < frames && guard < 64 && running_; ++guard) {
        if (tick_ == 0) startRow(out);
        tickFx(out);
        clock_ += tickLen;
        if (++tick_ >= speed_) { // the next row
            tick_ = 0;
            if (nextRow_ >= 0) { row_ = nextRow_; nextRow_ = -1; }
            else if (++row_ >= Rows()) {
                if (Get(kLoop) >= .5f) row_ = 0;
                else { stop(out); return; }
            }
        }
    }
    clock_ -= frames;
}

std::unique_ptr<Effect> MakeTrackerFx() { return std::make_unique<TrackerFx>(); }

} // namespace daw
