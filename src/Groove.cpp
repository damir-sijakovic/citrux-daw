#include "Groove.h"
#include "AppState.h"
#include "Presets.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

namespace fs = std::filesystem;

namespace daw {

namespace {

float hash01(uint32_t x) // 0..1, fixed for a note and a repeat
{
    x ^= x >> 16; x *= 0x7feb352dU; x ^= x >> 15; x *= 0x846ca68bU; x ^= x >> 16;
    return float(x & 0xffffff) / float(0xffffff);
}

std::vector<float> floats(const std::string& s)
{
    std::vector<float> v;
    std::stringstream ss(s);
    std::string item;
    while (std::getline(ss, item, ',')) v.push_back(float(std::atof(item.c_str())));
    return v;
}

} // namespace

void GrooveNote(const Groove& g, double amount, const Note& n, int rep, double& start, int& velocity)
{
    start = n.start;
    velocity = n.velocity;
    if (!g.on() || amount <= 0) return;
    const double base = g.base;
    const long steps = long(g.timing.size());
    auto wrap = [steps](long i) { return size_t(((i % steps) + steps) % steps); };
    const long i = long(std::floor(n.start / base + .5)); // the nearest step
    const size_t k = wrap(i);
    const double grid = double(i) * base;
    double s = grid + (n.start - grid) * (1 - std::clamp(double(g.quantize) * amount, 0.0, 1.0)); // toward the grid
    // the groove warps time: each step moves by its offset, the time between two steps in proportion
    const double u = std::max(0.0, s / base);
    const long i0 = long(std::floor(u));
    const double f = u - double(i0);
    const double off = (1 - f) * g.timing[wrap(i0)] + f * g.timing[wrap(i0 + 1)];
    s += off * base * g.amountTiming * amount;
    if (g.random > 0) s += (hash01(uint32_t(n.id) * 2654435761U ^ uint32_t(rep) * 40503U) - .5) * .5 * base * g.random * amount;
    start = std::max(0.0, s);
    const float fv = k < g.velocity.size() ? g.velocity[k] : 1.f;
    velocity = std::clamp(int(std::lround(n.velocity * (1 + (fv - 1) * g.amountVelocity * amount))), 1, 127);
}

std::string GrooveDir() { return PresetRoot() + "/groove"; }

std::vector<GrooveFile> GrooveFiles()
{
    std::vector<GrooveFile> out;
    std::error_code ec;
    for (const fs::path& dir : {fs::path(GrooveDir()), fs::path(UserFilesDir()) / "presets" / "groove"}) {
        std::vector<GrooveFile> v;
        for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
            if (it->is_regular_file(ec) && it->path().extension() == ".groove") v.push_back({it->path().stem().string(), it->path().string()});
        ec.clear();
        std::sort(v.begin(), v.end(), [](const GrooveFile& a, const GrooveFile& b) { return a.name < b.name; });
        out.insert(out.end(), v.begin(), v.end());
    }
    return out;
}

bool LoadGroove(const std::string& path, Groove& g, std::string& error)
{
    std::ifstream in(path);
    if (!in) { error = "can not read " + path; return false; }
    std::map<std::string, std::string> v;
    std::string line;
    while (std::getline(in, line)) {
        const size_t eq = line.find('=');
        if (eq != std::string::npos) v[line.substr(0, eq)] = line.substr(eq + 1);
    }
    if (v["kind"] != "groove") { error = fs::path(path).filename().string() + " is not a groove"; return false; }
    std::vector<float> t = floats(v["timing"]), vel = floats(v["velocity"]);
    const double base = std::atof(v["base"].c_str());
    if (t.empty() || t.size() > 256 || base <= 0) { error = fs::path(path).filename().string() + ": no steps"; return false; }
    vel.resize(t.size(), 1.f);
    for (float& x : t) x = std::clamp(x, -.5f, .5f);
    for (float& x : vel) x = std::clamp(x, .2f, 2.f);
    g.timing = std::move(t);
    g.velocity = std::move(vel);
    g.base = base;
    g.name = fs::path(path).stem().string();
    return true;
}

bool SaveGroove(const Groove& g, const std::string& path, std::string& error)
{
    std::error_code ec;
    fs::create_directories(fs::path(path).parent_path(), ec);
    std::ofstream o(path);
    if (!o) { error = "can not write " + path; return false; }
    o << "kind=groove\nbase=" << g.base << "\ntiming=";
    for (size_t i = 0; i < g.timing.size(); ++i) o << (i ? "," : "") << std::round(g.timing[i] * 1000) / 1000;
    o << "\nvelocity=";
    for (size_t i = 0; i < g.timing.size(); ++i) o << (i ? "," : "") << std::round((i < g.velocity.size() ? g.velocity[i] : 1.f) * 1000) / 1000;
    o << "\n";
    if (!o) { error = "can not write " + path; return false; }
    return true;
}

bool ExtractGroove(const std::vector<Note>& notes, double length, double base, const std::string& name, Groove& g)
{
    if (notes.empty() || base <= 0) return false;
    const size_t steps = size_t(std::clamp(std::lround(std::min(std::max(length, base), 8.0) / base), 1L, 256L)); // up to 2 bars
    std::vector<double> off(steps, 0), vel(steps, 0);
    std::vector<int> count(steps, 0);
    double velSum = 0;
    for (const Note& n : notes) {
        const long i = long(std::floor(n.start / base + .5));
        const size_t k = size_t(i % long(steps));
        off[k] += (n.start - double(i) * base) / base;
        vel[k] += n.velocity;
        ++count[k];
        velSum += n.velocity;
    }
    const double velMean = velSum / double(notes.size());
    g.name = name;
    g.base = base;
    g.timing.assign(steps, 0.f);
    g.velocity.assign(steps, 1.f);
    for (size_t k = 0; k < steps; ++k)
        if (count[k]) {
            g.timing[k] = float(std::clamp(off[k] / count[k], -.5, .5));
            g.velocity[k] = float(std::clamp(vel[k] / count[k] / std::max(1.0, velMean), .2, 2.0));
        }
    return true;
}

bool GrooveFromMidi(const std::string& path, double base, Groove& g, std::string& error)
{
    Song tmp;
    Pattern& p = tmp.addPattern(0);
    const int id = p.id;
    if (!ImportMidi(tmp, id, path, error)) return false;
    const Pattern* q = tmp.findPattern(id);
    double end = 0;
    for (const Note& n : q->notes) end = std::max(end, n.start + n.length);
    if (!ExtractGroove(q->notes, std::ceil(end / 4 - 1e-9) * 4, base, fs::path(path).stem().string(), g)) { error = "no notes in " + path; return false; }
    return true;
}

bool AssignGroove(Pattern& p, const std::string& path, std::string& error)
{
    if (path.empty()) { p.groove = Groove{}; State().touch(); return true; }
    Groove g = p.groove.on() ? p.groove : Groove{};
    if (!LoadGroove(path, g, error)) return false;
    p.groove = std::move(g);
    State().touch();
    return true;
}

bool SaveNewGroove(Groove& g, std::string& path, std::string& error)
{
    std::string name;
    for (char c : g.name) name += c == '/' || c == '\\' || c == ':' ? '-' : c;
    if (name.empty()) name = "Groove";
    std::error_code ec;
    path = GrooveDir() + "/" + name + ".groove";
    for (int k = 2; fs::exists(path, ec) && k < 1000; ++k) path = GrooveDir() + "/" + name + " " + std::to_string(k) + ".groove";
    g.name = fs::path(path).stem().string();
    return SaveGroove(g, path, error);
}

bool CommitGroove(Pattern& p, double amount)
{
    if (!p.groove.on()) return false;
    for (Note& n : p.notes) {
        double s = n.start;
        int v = n.velocity;
        GrooveNote(p.groove, amount, n, 0, s, v);
        n.start = std::min(s, std::max(0.0, p.length - 1.0 / 64));
        n.velocity = v;
    }
    std::sort(p.notes.begin(), p.notes.end(), [](const Note& a, const Note& b) { return a.start < b.start; });
    p.groove = Groove{};
    return true;
}

} // namespace daw
