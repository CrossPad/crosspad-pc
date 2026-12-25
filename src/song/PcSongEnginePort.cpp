// The song engine on PC: a worker task, malloc'd rings, projects
// in <sdcard_path>/SONGS, the current project in SONGS/.current, and a bounce
// records the capture bus PcAudioModule renders beside the two it plays.

#include "PcSongEnginePort.hpp"

#include "crosspad-mixer/AudioMixerEngine.hpp"
#include "crosspad/platform/PlatformServices.hpp"
#include "crosspad/sequencer/MetronomeNode.hpp"
#include "crosspad/live/LiveSongEngine.hpp"
#include "crosspad/song/SongEngine.hpp"
#include "twin/Follow.hpp"
#include "pc_stubs/pc_platform.h"
#include "sequencer/PcSequencer.hpp"

#include "freertos/semphr.h"
#include "freertos/task.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>

namespace {

constexpr const char* kSongsDir = "/SONGS";
constexpr const char* kCurrentFile = "/.current";

class PcSongPlatform final : public crosspad::ISongEnginePlatform {
public:
    PcSongPlatform(AudioMixerEngine& mixer, uint8_t captureBus)
        : mixer_(mixer), bus_(captureBus), wake_(xSemaphoreCreateBinary()) {}

    bool startWorker(void (*entry)(void*), void* arg) override {
        return xTaskCreate(entry, "song_io", 0, arg, 1, nullptr) == pdPASS;
    }
    void joinWorker() override {}   // the engine lives as long as the process
    void wake() override { xSemaphoreGive(wake_); }
    void waitWake(uint32_t ms) override {
        xSemaphoreTake(wake_, ms == UINT32_MAX ? portMAX_DELAY : pdMS_TO_TICKS(ms));
    }
    void sleepMs(uint32_t ms) override { vTaskDelay(ms ? pdMS_TO_TICKS(ms) : 1); }
    int64_t nowUs() override {
        return std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    void* allocRingSegment(size_t bytes, uint32_t) override { return std::malloc(bytes); }
    void freeRingSegment(void* p) override { std::free(p); }
    void* allocScratch(size_t bytes) override { return std::malloc(bytes); }
    size_t freeMemoryBytes() override { return SIZE_MAX; }

    bool storageReady() override { return !pc_platform_get_sdcard_path().empty(); }
    void yieldIo() override {}
    const char* songsRoot() override {
        std::lock_guard<std::mutex> l(rootMutex_);
        root_ = pc_platform_get_sdcard_path() + kSongsDir;
        return root_.c_str();
    }
    std::string loadCurrent() override {
        std::ifstream f(std::string(songsRoot()) + kCurrentFile);
        std::string name;
        std::getline(f, name);
        return name;
    }
    void saveCurrent(const std::string& name) override {
        std::ofstream(std::string(songsRoot()) + kCurrentFile) << name << '\n';
    }

    void beginPadsCapture() override {
        gain_ = mixer_.getOutputVolume(bus_);
        muted_ = mixer_.isOutputMuted(bus_);
        mixer_.setOutputVolume(bus_, 1.0f);
        mixer_.setOutputMute(bus_, false);   // a muted bus records silence
    }
    void endPadsCapture() override {
        mixer_.setOutputVolume(bus_, gain_);
        mixer_.setOutputMute(bus_, muted_);
    }

    void songOpened(const crosspad::AudioSong& song) override {
        if (auto* fn = openHandler_.load(std::memory_order_acquire)) fn(song);
    }
    void setOpenHandler(void (*fn)(const crosspad::AudioSong&)) {
        openHandler_.store(fn, std::memory_order_release);
    }

    void log(bool warning, const char* msg) override {
        std::fprintf(stderr, "[Song]%s %s\n", warning ? " warning:" : "", msg);
    }

private:
    AudioMixerEngine& mixer_;
    uint8_t bus_;
    SemaphoreHandle_t wake_;
    std::mutex rootMutex_;
    std::string root_;
    float gain_ = 1.0f;
    bool muted_ = false;
    std::atomic<void (*)(const crosspad::AudioSong&)> openHandler_{nullptr};
};

crosspad::SongEngine* s_engine = nullptr;
PcSongPlatform* s_platform = nullptr;
crosspad::live::LiveSongEngine* s_live = nullptr;   // in a view of a CrossPad

} // namespace

namespace crosspad_pc {

void song_engine_init(AudioMixerEngine& mixer, uint8_t audibleOutputs, uint8_t captureBus)
{
    /* For the life of the process, which ends without destructors: the audio
     * thread may call rtCapture() until the very end. */
    static PcSongPlatform platform(mixer, captureBus);
    s_platform = &platform;
    static crosspad::SongEngine engine(platform, getMetronome(), getSequencer());
    s_engine = &engine;
    const auto ch = mixer.addChannel(&engine, "Song");
    if (ch != kMixerInvalidChannelId) {
        /* Audible outputs only: the song must not end up inside its own clips. */
        for (uint8_t o = 0; o < audibleOutputs; ++o) mixer.setRouteEnabled(ch, o, true);
    }
    crosspad::getPlatformServices().songEngine = &engine;
    if (!twin_view::active()) return;
    static crosspad::live::LiveSongEngine live(engine, crosspad::live::boardModel());
    s_live = &live;
    crosspad::getPlatformServices().songEngine = &live;
}

bool song_engine_follow() { return s_live && s_live->follow(); }
bool song_engine_missing() { return s_live && s_live->songMissing(); }
void song_engine_reopen() { if (s_live) s_live->reopen(); }

bool song_engine_as_on_card()
{
    if (!s_engine) return true;
    crosspad::AudioSong here, card;
    {
        std::lock_guard<std::recursive_mutex> l(s_engine->songMutex());
        here = s_engine->song();
    }
    if (here.dir.empty() || card.load(here.dir) != crosspad::SongLoad::Loaded) return true;
    /* As the file of each would be. */
    const std::string dir = pc_platform_resolve_profile_dir() + "/compare_song";
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::u8path(dir), ec);
    auto text = [&](crosspad::AudioSong& s) {
        s.dir = dir;
        std::stringstream out;
        if (s.save()) out << std::ifstream(std::filesystem::u8path(dir + "/" + crosspad::AudioSong::fileName()), std::ios::binary).rdbuf();
        return out.str();
    };
    return text(here) == text(card);
}

void song_engine_rt_capture(const float* bus, uint32_t frames)
{
    if (s_engine) s_engine->rtCapture(bus, frames);
}

void song_engine_set_open_handler(void (*fn)(const crosspad::AudioSong& song))
{
    if (s_platform) s_platform->setOpenHandler(fn);
}

} // namespace crosspad_pc
