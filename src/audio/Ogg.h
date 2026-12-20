#pragma once
// Ogg Vorbis files for the samplers (LoadWav reads them too), decoded with stb_vorbis.
#include "audio/Sampler.h" // SampleData
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace daw {

bool IsOgg(const std::vector<uint8_t>& file);
std::shared_ptr<SampleData> DecodeOgg(const std::vector<uint8_t>& file, std::string& error);

} // namespace daw
