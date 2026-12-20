#include "audio/Ogg.h"
#include <cstring>

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wsign-conversion"
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wold-style-cast"
#pragma GCC diagnostic ignored "-Wuseless-cast"
#pragma GCC diagnostic ignored "-Wdouble-promotion"
#pragma GCC diagnostic ignored "-Wcast-qual"
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wmisleading-indentation"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-value"
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_NO_PUSHDATA_API
#include "stb/stb_vorbis.c"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace daw {

bool IsOgg(const std::vector<uint8_t>& file)
{
    return file.size() >= 4 && std::memcmp(file.data(), "OggS", 4) == 0;
}

std::shared_ptr<SampleData> DecodeOgg(const std::vector<uint8_t>& file, std::string& error)
{
    int err = 0;
    stb_vorbis* v = stb_vorbis_open_memory(file.data(), int(file.size()), &err, nullptr);
    if (!v) { error = "not an Ogg Vorbis file (or a broken one)"; return nullptr; }
    const stb_vorbis_info info = stb_vorbis_get_info(v);
    if (info.channels <= 0 || info.sample_rate == 0) { stb_vorbis_close(v); error = "broken Ogg Vorbis file"; return nullptr; }
    auto out = std::make_shared<SampleData>();
    out->rate = int(info.sample_rate);
    out->channels = info.channels >= 2 ? 2 : 1; // more channels: the first two
    const unsigned total = stb_vorbis_stream_length_in_samples(v);
    if (total) out->data.reserve(size_t(total) * size_t(out->channels));
    for (;;) {
        float** pcm = nullptr;
        const int n = stb_vorbis_get_frame_float(v, nullptr, &pcm);
        if (n <= 0) break;
        for (int i = 0; i < n; ++i)
            for (int c = 0; c < out->channels; ++c) out->data.push_back(pcm[c][i]);
    }
    stb_vorbis_close(v);
    out->frames = out->data.size() / size_t(out->channels);
    if (!out->frames) { error = "empty Ogg Vorbis file"; return nullptr; }
    return out;
}

} // namespace daw
