#include "audio/Sampler.h"
#include "audio/Flac.h"
#include "audio/Ogg.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace daw {

/* ------------------------------------------------------------ WAV */

namespace {
uint32_t u32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | uint32_t(p[3]) << 24; }
uint16_t u16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }
} // namespace

std::shared_ptr<SampleData> LoadWav(const std::string& path, std::string& error)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) { error = "cannot open " + path; return nullptr; }
    std::vector<uint8_t> f((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (IsFlac(f) || IsOgg(f)) { // FLAC (audio/Flac.cpp), Ogg Vorbis (audio/Ogg.cpp)
        auto s = IsFlac(f) ? DecodeFlac(f, error) : DecodeOgg(f, error);
        if (!s) { error += ": " + path; return nullptr; }
        s->path = path;
        s->name = std::filesystem::path(path).stem().string();
        return s;
    }
    if (f.size() < 12 || std::memcmp(f.data(), "RIFF", 4) != 0 || std::memcmp(f.data() + 8, "WAVE", 4) != 0) {
        error = "not a WAV file: " + path;
        return nullptr;
    }
    int format = 0, channels = 0, rate = 0, bits = 0, align = 0;
    const uint8_t* data = nullptr;
    size_t dataSize = 0;
    for (size_t p = 12; p + 8 <= f.size();) {
        const uint8_t* c = f.data() + p;
        const size_t size = u32(c + 4);
        const size_t avail = std::min(size, f.size() - p - 8); // tolerate a truncated last chunk
        if (!std::memcmp(c, "fmt ", 4) && avail >= 16) {
            format = u16(c + 8);
            channels = u16(c + 10);
            rate = int(u32(c + 12));
            align = u16(c + 20);
            bits = u16(c + 22);
            if (format == 0xFFFE && avail >= 26) format = u16(c + 8 + 24); // WAVE_FORMAT_EXTENSIBLE: sub-format GUID
        } else if (!std::memcmp(c, "data", 4)) {
            data = c + 8;
            dataSize = avail;
        }
        p += 8 + size + (size & 1);
    }
    if (!data || channels <= 0 || rate <= 0) { error = "broken WAV (no fmt/data): " + path; return nullptr; }
    const bool pcm = format == 1, flt = format == 3;
    if (!(pcm && (bits == 8 || bits == 16 || bits == 24 || bits == 32)) && !(flt && (bits == 32 || bits == 64))) {
        error = "unsupported WAV format " + std::to_string(format) + "/" + std::to_string(bits) + " bit (MP3 renamed to .wav?): " + path;
        return nullptr;
    }
    const int bytes = bits / 8;
    if (align < bytes * channels) align = bytes * channels;

    auto s = std::make_shared<SampleData>();
    s->path = path;
    s->name = std::filesystem::path(path).stem().string();
    s->rate = rate;
    s->channels = std::min(channels, 2);
    s->frames = dataSize / align;
    s->data.resize(s->frames * s->channels);
    for (size_t i = 0; i < s->frames; ++i)
        for (int ch = 0; ch < s->channels; ++ch) {
            const uint8_t* p = data + i * align + ch * bytes;
            float v = 0;
            if (flt) {
                if (bits == 32) { float x; std::memcpy(&x, p, 4); v = x; }
                else { double x; std::memcpy(&x, p, 8); v = float(x); }
            } else if (bits == 8) v = (p[0] - 128) / 128.f;
            else if (bits == 16) v = int16_t(u16(p)) / 32768.f;
            else if (bits == 24) v = (int32_t(uint32_t(p[0]) << 8 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 24) >> 8) / 8388608.f;
            else v = int32_t(u32(p)) / 2147483648.f;
            s->data[i * s->channels + ch] = v;
        }
    if (s->frames < 2) { error = "empty WAV: " + path; return nullptr; }
    return s;
}

/* ------------------------------------------------------------ params */

void SamplerParams::Reset()
{
    root = 60;
    oneShot = false; // a sample stops when its note ends (1-Shot: plays to its end, e.g. drum hits)
    reverse = false;
    loop = false;
    cut = false;
    attack = 0.f;
    release = 0.05f;
    start = 0.f;
    end = 1.f;
    fadeOut = 0.f;
    clip = false;
}

/* ------------------------------------------------------------ voices */

void Sampler::SetSample(std::shared_ptr<const SampleData> s)
{
    Kill();
    sample_ = std::move(s);
}

void Sampler::Kill()
{
    for (Voice& v : voices_) v.stage = Stage::Off;
}

int Sampler::Active() const
{
    int n = 0;
    for (const Voice& v : voices_) n += v.stage != Stage::Off;
    return n;
}

void Sampler::NoteOn(int key, float velocity, int outRate, int from, float glideSec)
{
    if (!sample_ || !params_ || outRate <= 0) return;
    const SampleData& s = *sample_;
    outRate_ = outRate;
    const int root = params_->root.load(std::memory_order_relaxed);
    if (from >= 0) // legato glide: the voice playing `from` slides to `key`, no new start
        for (Voice& x : voices_)
            if (x.stage != Stage::Off && x.stage != Stage::Release && x.held && x.key == from) {
                x.key = uint8_t(key);
                x.target = float(key - root);
                x.glide = std::fabs(x.target - x.pitch) / std::max(glideSec, .001f);
                x.age = ++counter_;
                return;
            }

    if (params_->cut.load(std::memory_order_relaxed)) // Cut: what still plays fades out fast
        for (Voice& x : voices_)
            if (x.stage != Stage::Off) {
                x.held = false;
                x.releaseDec = std::max(x.env, 1e-4f) / std::max(1.f, .005f * float(outRate));
                x.stage = Stage::Release;
            }

    // free voice, else steal the oldest releasing one, else the oldest
    Voice* v = nullptr;
    for (Voice& x : voices_)
        if (x.stage == Stage::Off) { v = &x; break; }
    if (!v) {
        auto older = [](const Voice& a, const Voice& b) { return a.age < b.age; };
        for (Voice& x : voices_)
            if (x.stage == Stage::Release && (!v || older(x, *v))) v = &x;
        if (!v) v = &*std::min_element(std::begin(voices_), std::end(voices_), older);
    }

    const float a = std::clamp(params_->start.load(std::memory_order_relaxed), 0.f, 1.f);
    const float b = std::clamp(params_->end.load(std::memory_order_relaxed), 0.f, 1.f);
    const double last = double(s.frames - 1);
    v->lo = std::floor(std::min(a, b) * last);
    v->hi = std::min(last, std::max(v->lo + 1, std::floor(std::max(a, b) * last)));
    v->dir = params_->reverse.load(std::memory_order_relaxed) ? -1 : 1;
    v->pos = v->dir > 0 ? v->lo : v->hi;
    v->target = float(key - root);
    v->pitch = from >= 0 ? float(from - root) : v->target; // a glide from a note no longer sounding starts at its pitch
    v->glide = from >= 0 ? std::fabs(v->target - v->pitch) / std::max(glideSec, .001f) : 0;
    v->step = std::pow(2.0, v->pitch / 12.0) * s.rate / outRate;
    v->key = uint8_t(key);
    v->held = true;
    v->gain = std::clamp(velocity, 0.f, 1.f);
    const float att = params_->attack.load(std::memory_order_relaxed);
    if (att > 0) {
        v->env = 0;
        v->attackInc = 1.f / std::max(1.f, att * outRate);
        v->stage = Stage::Attack;
    } else {
        v->env = 1;
        v->stage = Stage::Sustain;
    }
    v->age = ++counter_;
}

void Sampler::release(Voice& v, int outRate)
{
    v.held = false;
    // even a 0 release fades over ~1 ms so cutting a note does not click
    const float rel = std::max(params_ ? params_->release.load(std::memory_order_relaxed) : 0.f, .001f);
    v.releaseDec = std::max(v.env, 1e-4f) / std::max(1.f, rel * outRate);
    v.stage = Stage::Release;
}

void Sampler::NoteOff(int key, int outRate)
{
    if (!params_ || (params_->oneShot.load(std::memory_order_relaxed) && !params_->loop.load(std::memory_order_relaxed))) {
        for (Voice& v : voices_)
            if (v.key == key) v.held = false;
        return;
    }
    for (Voice& v : voices_)
        if (v.stage != Stage::Off && v.stage != Stage::Release && v.held && v.key == key) release(v, outRate);
}

void Sampler::ReleaseAll(int outRate)
{
    for (Voice& v : voices_)
        if (v.stage != Stage::Off && v.stage != Stage::Release) release(v, outRate);
}

void Sampler::Render(float* out, int frames)
{
    if (!sample_) return;
    const SampleData& s = *sample_;
    const float* d = s.data.data();
    const bool stereo = s.channels == 2;
    for (Voice& v : voices_) {
        if (v.stage == Stage::Off) continue;
        for (int i = 0; i < frames; ++i) {
            if ((i & 15) == 0 && v.pitch != v.target) { // glide: move the pitch, every 16 frames
                const float d = v.glide * 16.f / float(outRate_);
                v.pitch = std::fabs(v.target - v.pitch) <= d ? v.target : v.pitch + (v.target > v.pitch ? d : -d);
                v.step = std::pow(2.0, v.pitch / 12.0) * s.rate / outRate_;
            }
            // end of the playable range
            const bool looping = params_ && params_->loop.load(std::memory_order_relaxed) && v.hi > v.lo;
            if (v.dir > 0 ? v.pos > v.hi : v.pos < v.lo) {
                if (!looping) { v.stage = Stage::Off; break; }
                const double len = v.hi - v.lo; // loop: back to the other end (the fraction kept)
                while (v.pos > v.hi) v.pos -= len;
                while (v.pos < v.lo) v.pos += len;
            }
            // envelope
            if (v.stage == Stage::Attack) {
                v.env += v.attackInc;
                if (v.env >= 1) { v.env = 1; v.stage = Stage::Sustain; }
            } else if (v.stage == Stage::Release) {
                v.env -= v.releaseDec;
                if (v.env <= 0) { v.stage = Stage::Off; break; }
            }
            // linear interpolation between frame n and n + 1
            const size_t n = size_t(v.pos);
            const float t = float(v.pos - double(n));
            const size_t n1 = std::min(n + 1, s.frames - 1);
            float g = v.gain * v.env;
            if (params_) { // fade out over the end of the played range
                const float fo = params_->fadeOut.load(std::memory_order_relaxed);
                if (fo > 0 && !looping) {
                    const double left = (v.dir > 0 ? v.hi - v.pos : v.pos - v.lo) / (v.step * tune_) / outRate_; // seconds left
                    if (left < fo) g *= float(left / fo);
                }
            }
            float l, r;
            if (stereo) {
                l = d[2 * n] + (d[2 * n1] - d[2 * n]) * t;
                r = d[2 * n + 1] + (d[2 * n1 + 1] - d[2 * n + 1]) * t;
            } else {
                l = r = d[n] + (d[n1] - d[n]) * t;
            }
            out[2 * i] += l * g;
            out[2 * i + 1] += r * g;
            v.pos += v.step * tune_ * v.dir;
        }
    }
}

} // namespace daw
