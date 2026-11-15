#pragma once
// FLAC files for the samplers (LoadWav reads them too).
#include "audio/Sampler.h" // SampleData
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace daw {

bool IsFlac(const std::vector<uint8_t>& file);
std::shared_ptr<SampleData> DecodeFlac(const std::vector<uint8_t>& file, std::string& error);

} // namespace daw
