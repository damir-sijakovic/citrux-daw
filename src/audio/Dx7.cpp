#include "audio/Dx7.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>

namespace daw {

namespace {

// Unpacked voice layout: operator 6 first, 21 bytes each, then the voice parameters.
enum { R1 = 0, L1 = 4, BP = 8, LD = 9, RD = 10, LC = 11, RC = 12, RS = 13, AMS = 14, KVS = 15, OL = 16, MODE = 17, FC = 18, FF = 19, DET = 20 };
enum { ALG = 134, FB = 135, LFS = 137, LFD = 138, PMD = 139, AMD = 140, LFW = 142, PMS = 143, TRNSP = 144, NAME = 145 };

void unpack(const uint8_t* p, std::array<uint8_t, 155>& u)
{
    for (int o = 0; o < 6; ++o) {
        const uint8_t* s = p + 17 * o;
        uint8_t* d = u.data() + 21 * o;
        for (int k = 0; k < 11; ++k) d[k] = s[k] & 127;
        d[LC] = s[11] & 3;
        d[RC] = (s[11] >> 2) & 3;
        d[RS] = s[12] & 7;
        d[DET] = (s[12] >> 3) & 15;
        d[AMS] = s[13] & 3;
        d[KVS] = (s[13] >> 2) & 7;
        d[OL] = s[14] & 127;
        d[MODE] = s[15] & 1;
        d[FC] = (s[15] >> 1) & 31;
        d[FF] = s[16] & 127;
    }
    for (int k = 0; k < 8; ++k) u[size_t(126 + k)] = p[102 + k] & 127;
    u[ALG] = p[110] & 31;
    u[FB] = p[111] & 7;
    u[136] = (p[111] >> 3) & 1; // oscillator key sync
    u[LFS] = p[112] & 127;
    u[LFD] = p[113] & 127;
    u[PMD] = p[114] & 127;
    u[AMD] = p[115] & 127;
    u[141] = p[116] & 1; // LFO key sync
    u[LFW] = (p[116] >> 1) & 7;
    u[PMS] = (p[116] >> 4) & 7;
    u[TRNSP] = p[117] & 127;
    for (int k = 0; k < 10; ++k) u[size_t(NAME + k)] = p[118 + k] & 127;
}

std::string voiceName(const std::array<uint8_t, 155>& u)
{
    std::string n;
    for (int k = 0; k < 10; ++k) {
        char c = char(u[size_t(NAME + k)]);
        if (c < 32 || c > 126) c = ' ';
        if (c == ' ' && (n.empty() || n.back() == ' ')) continue;
        n += c;
    }
    while (!n.empty() && n.back() == ' ') n.pop_back();
    return n.empty() ? "(no name)" : n;
}

Dx7Voice makeVoice(const std::array<uint8_t, 155>& u)
{
    Dx7Voice v;
    v.d = u;
    for (size_t k = 0; k < NAME; ++k) v.d[k] = std::min<uint8_t>(v.d[k], 99); // garbage-proof
    v.name = voiceName(u);
    return v;
}

} // namespace

bool Dx7ReadSyx(const std::string& path, Dx7Bank& out, std::string& error)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) { error = "can not read " + path; return false; }
    const std::vector<uint8_t> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    out.path = path;
    out.name = std::filesystem::path(path).stem().string();
    out.voices.clear();
    std::array<uint8_t, 155> u{};
    const size_t n = data.size();
    for (size_t i = 0; i + 6 <= n; ++i) {
        if (data[i] != 0xF0 || data[i + 1] != 0x43) continue;
        if (data[i + 3] == 0x09 && i + 6 + 4096 <= n) { // 32-voice bulk dump (packed)
            for (int v = 0; v < 32; ++v) {
                unpack(&data[i + 6 + 128 * size_t(v)], u);
                out.voices.push_back(makeVoice(u));
            }
            i += 6 + 4096 - 1;
        } else if (data[i + 3] == 0x00 && i + 6 + 155 <= n) { // single voice
            std::copy(&data[i + 6], &data[i + 6 + 155], u.begin());
            out.voices.push_back(makeVoice(u));
            i += 6 + 155 - 1;
        }
    }
    if (out.voices.empty() && n == 4096) // a bank without the sysex header
        for (int v = 0; v < 32; ++v) {
            unpack(&data[128 * size_t(v)], u);
            out.voices.push_back(makeVoice(u));
        }
    if (out.voices.empty()) error = "no DX7 voices in " + path;
    return !out.voices.empty();
}

bool Dx7SaveVoice(const std::string& dir, const std::array<uint8_t, 155>& voice, std::string& path, std::string& error)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::create_directories(dir, ec);
    path = (fs::path(dir) / "My voices.syx").string();
    Dx7Bank bank;
    std::string ignore;
    if (fs::exists(path, ec)) Dx7ReadSyx(path, bank, ignore);
    const Dx7Voice v = makeVoice(voice);
    bool replaced = false;
    for (Dx7Voice& x : bank.voices)
        if (x.name == v.name) { x = v; replaced = true; break; }
    if (!replaced) bank.voices.push_back(v);
    std::vector<uint8_t> out;
    for (const Dx7Voice& x : bank.voices) { // F0 43 00 00 01 1B, the 155 bytes, checksum, F7
        out.insert(out.end(), {0xF0, 0x43, 0x00, 0x00, 0x01, 0x1B});
        int sum = 0;
        for (uint8_t b : x.d) { out.push_back(b & 127); sum += b & 127; }
        out.push_back(uint8_t((128 - (sum & 127)) & 127));
        out.push_back(0xF7);
    }
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f.write(reinterpret_cast<const char*>(out.data()), std::streamsize(out.size()))) { error = "can not write " + path; return false; }
    return true;
}

std::vector<Dx7Bank> Dx7Banks(const std::string& root, const std::string& userDir)
{
    namespace fs = std::filesystem;
    std::vector<Dx7Bank> banks;
    for (const fs::path& dir : {fs::path(root) / "resources" / "dx7", fs::path(userDir)}) {
        if (dir.empty()) continue;
        std::error_code ec;
        for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            std::string ext = it->path().extension().string();
            for (char& c : ext) c = char(std::tolower(static_cast<unsigned char>(c)));
            if (ext != ".syx" || !it->is_regular_file(ec)) continue;
            Dx7Bank b;
            std::string err;
            if (Dx7ReadSyx(it->path().string(), b, err)) banks.push_back(std::move(b));
        }
    }
    std::sort(banks.begin(), banks.end(), [](const Dx7Bank& a, const Dx7Bank& b) { return a.name < b.name; });
    return banks;
}

} // namespace daw
