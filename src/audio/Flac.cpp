// FLAC decoder (our own, after the format specification, RFC 9639): STREAMINFO, frames with
// CONSTANT / VERBATIM / FIXED / LPC subframes, Rice-coded residuals (both parameter widths and the
// escape code), wasted bits, and the left/side, side/right, mid/side stereo modes; 4-32 bit samples.
// Frames are read in order (no seeking); CRCs are not checked. Into SampleData (float, at most the
// first two channels).
#include "audio/Flac.h"
#include <algorithm>
#include <cstring>

namespace daw {

namespace {

class Bits {
public:
    Bits(const uint8_t* d, size_t n) : d_(d), n_(n) {}
    bool ok() const { return !bad_; }
    size_t bytePos() const { return pos_ >> 3; }
    void seekByte(size_t b) { pos_ = b << 3; }
    void align() { pos_ = (pos_ + 7) & ~size_t(7); }
    uint32_t bit()
    {
        if ((pos_ >> 3) >= n_) { bad_ = true; return 0; }
        const uint32_t b = (d_[pos_ >> 3] >> (7 - (pos_ & 7))) & 1;
        ++pos_;
        return b;
    }
    uint64_t u(int bits) // up to 64
    {
        uint64_t v = 0;
        while (bits > 0) {
            if ((pos_ >> 3) >= n_) { bad_ = true; return 0; }
            const int inByte = 8 - int(pos_ & 7), take = std::min(inByte, bits);
            const uint32_t byte = d_[pos_ >> 3];
            v = (v << take) | ((byte >> (inByte - take)) & ((1u << take) - 1));
            pos_ += size_t(take);
            bits -= take;
        }
        return v;
    }
    int64_t s(int bits) // two's complement
    {
        if (bits == 0) return 0;
        const uint64_t v = u(bits);
        return bits == 64 ? int64_t(v) : int64_t(v << (64 - bits)) >> (64 - bits);
    }
    uint32_t unary() // zeros before a one
    {
        uint32_t q = 0;
        while (!bad_ && bit() == 0) ++q;
        return q;
    }

private:
    const uint8_t* d_;
    size_t n_, pos_ = 0;
    bool bad_ = false;
};

bool residual(Bits& b, int order, int blockSize, int64_t* out)
{
    const uint32_t method = uint32_t(b.u(2));
    if (method > 1) return false;
    const int paramBits = method == 0 ? 4 : 5, escape = method == 0 ? 15 : 31;
    const int partOrder = int(b.u(4));
    const int parts = 1 << partOrder;
    int i = order;
    for (int p = 0; p < parts; ++p) {
        const int n = (blockSize >> partOrder) - (p == 0 ? order : 0);
        if (n < 0) return false;
        const int param = int(b.u(paramBits));
        if (param == escape) {
            const int raw = int(b.u(5));
            for (int k = 0; k < n; ++k) out[i++] = b.s(raw);
        } else {
            for (int k = 0; k < n; ++k) {
                const uint64_t v = (uint64_t(b.unary()) << param) | b.u(param);
                out[i++] = int64_t(v >> 1) ^ -int64_t(v & 1); // zigzag
            }
        }
        if (!b.ok()) return false;
    }
    return i == blockSize;
}

bool subframe(Bits& b, int bps, int blockSize, int64_t* out)
{
    if (b.bit() != 0) return false; // padding
    const int type = int(b.u(6));
    int wasted = 0;
    if (b.bit()) wasted = int(b.unary()) + 1;
    bps -= wasted;
    if (bps <= 0) return false;
    if (type == 0) { // CONSTANT
        const int64_t v = b.s(bps);
        std::fill(out, out + blockSize, v);
    } else if (type == 1) { // VERBATIM
        for (int i = 0; i < blockSize; ++i) out[i] = b.s(bps);
    } else if (type >= 8 && type <= 12) { // FIXED
        const int order = type & 7;
        if (order > blockSize) return false;
        for (int i = 0; i < order; ++i) out[i] = b.s(bps);
        if (!residual(b, order, blockSize, out)) return false;
        for (int i = order; i < blockSize; ++i) {
            int64_t p = 0;
            switch (order) {
            case 1: p = out[i - 1]; break;
            case 2: p = 2 * out[i - 1] - out[i - 2]; break;
            case 3: p = 3 * out[i - 1] - 3 * out[i - 2] + out[i - 3]; break;
            case 4: p = 4 * out[i - 1] - 6 * out[i - 2] + 4 * out[i - 3] - out[i - 4]; break;
            default: break;
            }
            out[i] += p;
        }
    } else if (type >= 32) { // LPC
        const int order = (type & 31) + 1;
        if (order > blockSize) return false;
        for (int i = 0; i < order; ++i) out[i] = b.s(bps);
        const int precision = int(b.u(4)) + 1;
        if (precision == 16) return false; // invalid
        const int shift = int(b.s(5));
        if (shift < 0) return false;
        int64_t coef[32];
        for (int i = 0; i < order; ++i) coef[i] = b.s(precision);
        if (!residual(b, order, blockSize, out)) return false;
        for (int i = order; i < blockSize; ++i) {
            int64_t sum = 0;
            for (int j = 0; j < order; ++j) sum += coef[j] * out[i - 1 - j];
            out[i] += sum >> shift;
        }
    } else return false;
    if (wasted)
        for (int i = 0; i < blockSize; ++i) out[i] = int64_t(uint64_t(out[i]) << wasted);
    return b.ok();
}

} // namespace

bool IsFlac(const std::vector<uint8_t>& f) { return f.size() >= 4 && std::memcmp(f.data(), "fLaC", 4) == 0; }

std::shared_ptr<SampleData> DecodeFlac(const std::vector<uint8_t>& f, std::string& error)
{
    if (!IsFlac(f)) { error = "not a FLAC file"; return nullptr; }
    Bits b(f.data(), f.size());
    b.seekByte(4);
    int rate = 0, channels = 0, bps = 0;
    uint64_t total = 0;
    for (bool last = false; !last;) { // metadata blocks
        last = b.bit();
        const int type = int(b.u(7));
        const size_t len = size_t(b.u(24));
        const size_t start = b.bytePos();
        if (!b.ok() || start + len > f.size()) { error = "broken FLAC header"; return nullptr; }
        if (type == 0) { // STREAMINFO
            b.u(16); b.u(16); b.u(24); b.u(24);
            rate = int(b.u(20));
            channels = int(b.u(3)) + 1;
            bps = int(b.u(5)) + 1;
            total = b.u(36);
        }
        b.seekByte(start + len);
    }
    if (rate <= 0 || channels <= 0 || bps < 4) { error = "FLAC without STREAMINFO"; return nullptr; }

    auto out = std::make_shared<SampleData>();
    out->rate = rate;
    out->channels = std::min(channels, 2);
    if (total) out->data.reserve(size_t(total) * size_t(out->channels));
    std::vector<int64_t> ch[8];
    while (b.ok() && b.bytePos() + 2 < f.size()) {
        // frame header (sync 0xFFF8 / 0xFFF9)
        if (b.u(14) != 0x3FFE) break;
        b.u(1); b.u(1);
        const int bsCode = int(b.u(4)), srCode = int(b.u(4)), chCode = int(b.u(4)), szCode = int(b.u(3));
        b.u(1);
        // the frame / sample number in "UTF-8" form: skip its continuation bytes
        uint32_t first = uint32_t(b.u(8));
        int extra = 0;
        while (first & 0x80) { ++extra; first <<= 1; first &= 0xFF; }
        if (extra) --extra;
        for (int i = 0; i < extra; ++i) b.u(8);
        int blockSize = 0;
        if (bsCode == 1) blockSize = 192;
        else if (bsCode >= 2 && bsCode <= 5) blockSize = 576 << (bsCode - 2);
        else if (bsCode == 6) blockSize = int(b.u(8)) + 1;
        else if (bsCode == 7) blockSize = int(b.u(16)) + 1;
        else if (bsCode >= 8) blockSize = 256 << (bsCode - 8);
        if (srCode == 12) b.u(8);
        else if (srCode == 13 || srCode == 14) b.u(16);
        b.u(8); // CRC-8
        static const int kSize[] = {0, 8, 12, 0, 16, 20, 24, 32};
        const int fbps = szCode == 0 ? bps : kSize[szCode];
        const int nch = chCode < 8 ? chCode + 1 : 2;
        if (blockSize <= 0 || fbps == 0 || chCode > 10 || nch > 8) break;
        for (int c = 0; c < nch; ++c) {
            ch[c].resize(size_t(blockSize));
            // the side channel carries one more bit
            const int sb = fbps + ((chCode == 8 && c == 1) || (chCode == 9 && c == 0) || (chCode == 10 && c == 1) ? 1 : 0);
            if (!subframe(b, sb, blockSize, ch[c].data())) { b.seekByte(f.size()); break; }
        }
        if (!b.ok()) break;
        b.align();
        b.u(16); // CRC-16
        for (int i = 0; i < blockSize; ++i) { // stereo decorrelation
            int64_t& a = ch[0][size_t(i)];
            int64_t& s = ch[1 < nch ? 1 : 0][size_t(i)];
            if (chCode == 8) s = a - s;           // left / side -> right
            else if (chCode == 9) a = a + s;      // side / right -> left
            else if (chCode == 10) {              // mid / side
                const int64_t mid = a * 2 + (s & 1);
                a = (mid + s) >> 1;
                s = (mid - s) >> 1;
            }
        }
        const float scale = 1.f / float(int64_t(1) << (fbps - 1));
        for (int i = 0; i < blockSize; ++i)
            for (int c = 0; c < out->channels; ++c) out->data.push_back(float(ch[c][size_t(i)]) * scale);
    }
    out->frames = out->data.size() / size_t(out->channels);
    if (out->frames == 0) { error = "no audio in the FLAC file"; return nullptr; }
    if (total && out->frames > total) { // the last frame may be padded
        out->frames = size_t(total);
        out->data.resize(out->frames * size_t(out->channels));
    }
    return out;
}

} // namespace daw
