// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// A waveform's picture, one min/max pair per column of the display: what the
// sampler's hi-res waveform is drawn from. Read from the file itself, not from
// the kit's waveform.cache, which is shared with the board and holds 600
// values a layer.

#include <cstdint>
#include <functional>
#include <string>

namespace crosspad_pc {

/// Up to @p frames interleaved frames from @p first into @p dst; returns how
/// many were read.
using WaveReader = std::function<uint32_t(uint32_t first, uint32_t frames, int16_t* dst)>;

/**
 * Columns of the frames [start, end), over all channels.
 *
 * With two or more frames a column, column i is exactly the lowest and highest
 * sample of the frames [start + i*n/cols, start + (i+1)*n/cols). With fewer it
 * is the lowest and highest point of the line through the samples over the
 * same span, so neighbouring columns meet. False when nothing could be read.
 */
bool wave_columns(const WaveReader& read, uint8_t channels, uint32_t start, uint32_t end,
                  uint32_t cols, int16_t* lo, int16_t* hi);

enum class WaveColumnsState : uint8_t { Ok, Pending, Failed };

/**
 * wave_columns() of a 16-bit WAV on disk, the results kept in RAM so that a
 * pad hit redraws without reading the file. A range too long to read within a
 * frame is left to a worker thread: Pending, ask again. @p path is a real
 * path; @p end 0 is the file's end.
 */
WaveColumnsState wave_columns_of_file(const std::string& path, uint32_t start, uint32_t end,
                                      uint32_t cols, int16_t* lo, int16_t* hi);

} // namespace crosspad_pc
