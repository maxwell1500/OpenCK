// OpenCK v4.0: Zero-Qt Bethesda FUZE (.fuz) container extractor and XWMA (.xwm) decoder.
// On Windows, XWMA/WMAv2 is decoded via dynamically loaded Media Foundation (zero static lib link).
#pragma once

#include "audio/AudioEngine.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace openck {

// Returns true when data begins with Bethesda's "FUZE" container magic.
bool IsFuzData(const uint8_t *data, size_t size);

// Returns true when data begins with a "RIFF".... "XWMA" header.
bool IsXwmData(const uint8_t *data, size_t size);

// Parses a Bethesda FUZE v1 container:
//   "FUZE" magic (4 bytes), u32 version == 1, u32 lipSize, lipData[lipSize], remaining audio bytes.
// Performs overflow-safe bounds checks and returns false with an explicit error on corrupt/truncated input.
bool ExtractFuzPayload(const uint8_t *data, size_t size, std::vector<uint8_t> &outXwmBytes,
                       std::vector<uint8_t> &outLipBytes, std::string &error);

// Decodes a RIFF/XWMA (WMAv2 0x0161 / WMA Pro 0x0162, with dpds packet timings) audio stream
// into signed 16-bit interleaved PCM. Uses dynamically loaded Media Foundation DLLs on Windows,
// or runtime dlopen of system libavcodec/libavutil on non-Windows (zero bundled/static codecs);
// returns false with a diagnostic message when the backend is unavailable or input is malformed.
bool DecodeXwm(const uint8_t *data, size_t size, PcmClip &out, std::string &error);

// Returns true on non-Windows platforms when system libavcodec + libavutil can be dlopen'd
// with WMAv2/WMA Pro decoders present. Always true check helper on non-Windows; on Windows
// use AudioEngine::SupportsXwmaDecoding().
bool HasRuntimeFfmpegXwmaBackend();

} // namespace openck
