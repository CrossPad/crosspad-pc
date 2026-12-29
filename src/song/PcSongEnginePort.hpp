#pragma once

#include <cstdint>

class AudioMixerEngine;
namespace crosspad { class AudioSong; }

namespace crosspad_pc {

/// The song engine on PC (crosspad/song/SongEngine): adds its "Song" channel
/// to @p mixer on the first @p audibleOutputs outputs, publishes it as
/// PlatformServices::songEngine, and records bounces from @p captureBus.
/// Needs the sequencer up first (sequencer_init).
void song_engine_init(AudioMixerEngine& mixer, uint8_t audibleOutputs, uint8_t captureBus);

/// A view of a CrossPad (twin/Follow.cpp): opens the song that one has open,
/// true when it was asked for now; and whether this card has it.
bool song_engine_follow();
bool song_engine_missing();
/// The open song is what its file on the card says; true, too, when that cannot be read.
bool song_engine_as_on_card();
void song_engine_reopen();

/// The audio thread's capture-bus tap (PcAudioModule::setCaptureTap).
void song_engine_rt_capture(const float* bus, uint32_t frames);

/// @p fn runs on the engine's worker each time a song opens.
void song_engine_set_open_handler(void (*fn)(const crosspad::AudioSong& song));

} // namespace crosspad_pc
