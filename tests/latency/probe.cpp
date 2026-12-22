// SPDX-License-Identifier: GPL-3.0-or-later
/**
 * @file probe.cpp
 * @brief How long a note takes to the sound server's sink, and whether what
 *        comes out is whole. scripts/audio_latency.py runs it; nothing is heard.
 *
 *   audio_probe PORT, then a line at a time, answered by a line of JSON:
 *     notes N <note-on json> <TAB> <note-off json>
 *     tone SECONDS HZ
 *     onsets SECONDS
 *
 * It is a sink itself, "latency_probe": no cable or second sound card is
 * needed, and what it takes it takes in the server's cycle that brought it (a
 * sink's monitor is a cycle late). Every cycle carries the time it began at,
 * on the clock this process reads too. It asks for no buffer size of its own:
 * what it measures is what the program under test got.
 *
 * notes: sends the command to the simulator's control port at random moments
 *        and gives the ms from there to the first sample that is not silence.
 * tone:  a steady sine is playing; counts the places where it is broken and
 *        the silent samples, and how often the server left a cycle out: that
 *        breaks the sine too, and is not the program's.
 * onsets: the samples at which something begins after 50 ms of silence.
 */

#include <pipewire/pipewire.h>
#include <spa/node/io.h>
#include <spa/param/audio/format-utils.h>

#include <algorithm>
#include <arpa/inet.h>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <random>
#include <sstream>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

struct Chunk {
    int64_t at;                 ///< ns, of its first sample
    uint64_t position;          ///< the server's count of samples there, the ones of cycles it skipped too
    std::vector<float> left;
};

struct Probe {
    pw_thread_loop* loop = nullptr;
    pw_stream* stream = nullptr;
    spa_hook hook{};
    const spa_io_position* position = nullptr;
    std::atomic<uint32_t> rate{0}, quantum{0};
    std::mutex lock;
    std::vector<Chunk> heard;

    std::vector<Chunk> take()
    {
        std::lock_guard<std::mutex> g(lock);
        return std::move(heard);
    }
};

int64_t now()
{
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000000000LL + t.tv_nsec;
}

void onIo(void* self, uint32_t id, void* area, uint32_t)
{
    if (id == SPA_IO_Position) static_cast<Probe*>(self)->position = static_cast<spa_io_position*>(area);
}

void onProcess(void* self)
{
    auto& p = *static_cast<Probe*>(self);
    pw_buffer* b = pw_stream_dequeue_buffer(p.stream);
    if (!b) return;
    const spa_data& d = b->buffer->datas[0];
    const uint32_t n = d.chunk->size / (2 * sizeof(float));
    const auto* in = reinterpret_cast<const float*>(static_cast<const uint8_t*>(d.data) + d.chunk->offset);
    if (p.position && n) {
        Chunk c{(int64_t)p.position->clock.nsec, p.position->clock.position, std::vector<float>(n)};
        for (uint32_t i = 0; i < n; ++i) c.left[i] = in[2 * i];
        p.rate = p.position->clock.rate.denom;
        p.quantum = (uint32_t)p.position->clock.duration;
        std::lock_guard<std::mutex> g(p.lock);
        p.heard.push_back(std::move(c));
    }
    pw_stream_queue_buffer(p.stream, b);
}

bool listen(Probe& p)
{
    static pw_stream_events events{};
    events.version = PW_VERSION_STREAM_EVENTS;
    events.io_changed = onIo;
    events.process = onProcess;
    p.loop = pw_thread_loop_new("probe", nullptr);
    auto* context = pw_context_new(pw_thread_loop_get_loop(p.loop), nullptr, 0);
    pw_thread_loop_start(p.loop);
    pw_thread_loop_lock(p.loop);
    auto* core = pw_context_connect(context, nullptr, 0);
    if (!core) return false;
    p.stream = pw_stream_new(core, "probe", pw_properties_new(
        PW_KEY_MEDIA_CLASS, "Audio/Sink", PW_KEY_NODE_NAME, "latency_probe", PW_KEY_NODE_DESCRIPTION, "Latency probe",
        PW_KEY_NODE_LATENCY, "8192/48000", SPA_KEY_AUDIO_POSITION, "FL,FR", nullptr));
    pw_stream_add_listener(p.stream, &p.hook, &events, &p);
    uint8_t space[1024];
    spa_pod_builder b = SPA_POD_BUILDER_INIT(space, sizeof space);
    spa_audio_info_raw info{};
    info.format = SPA_AUDIO_FORMAT_F32;
    info.rate = 48000;   // the graph's own
    info.channels = 2;
    info.position[0] = SPA_AUDIO_CHANNEL_FL;
    info.position[1] = SPA_AUDIO_CHANNEL_FR;
    const spa_pod* params[] = {spa_format_audio_raw_build(&b, SPA_PARAM_EnumFormat, &info)};
    const int err = pw_stream_connect(p.stream, PW_DIRECTION_INPUT, PW_ID_ANY,
        (pw_stream_flags)(PW_STREAM_FLAG_MAP_BUFFERS | PW_STREAM_FLAG_RT_PROCESS), params, 1);
    pw_thread_loop_unlock(p.loop);
    return err >= 0;
}

struct Control {
    int fd = -1;
    explicit Control(int port)
    {
        sockaddr_in to{};
        to.sin_family = AF_INET;
        to.sin_port = htons((uint16_t)port);
        to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        fd = ::socket(AF_INET, SOCK_STREAM, 0);
        if (::connect(fd, (sockaddr*)&to, sizeof to) != 0) { perror("control port"); exit(2); }
    }
    void send(const std::string& line)
    {
        const std::string s = line + "\n";
        if (::write(fd, s.data(), s.size()) < 0) exit(2);
        char c = 0;
        while (::read(fd, &c, 1) == 1 && c != '\n') {}
    }
};

void report(const char* what, std::vector<double> ms, int lost)
{
    std::sort(ms.begin(), ms.end());
    const auto at = [&](double q) { return ms.empty() ? 0.0 : ms[(size_t)(q * (ms.size() - 1) + 0.5)]; };
    printf("{\"what\":\"%s\",\"n\":%zu,\"lost\":%d,\"min\":%.2f,\"p5\":%.2f,\"median\":%.2f,\"p95\":%.2f,\"max\":%.2f",
           what, ms.size(), lost, at(0), at(.05), at(.5), at(.95), at(1));
}

} // namespace

int main(int argc, char** argv)
{
    if (argc != 2) return 2;
    pw_init(nullptr, nullptr);
    Probe p;
    if (!listen(p)) { fprintf(stderr, "no sound server\n"); return 2; }
    puts("ready");
    fflush(stdout);

    constexpr float kSilence = 1e-4f;
    std::string line;
    for (int c; (c = getchar()) != EOF;) {
        if (c != '\n') { line += (char)c; continue; }
        std::istringstream in(line);
        line.clear();
        std::string mode;
        double amount = 0;
        in >> mode >> amount >> std::ws;
        p.take();
        if (mode == "notes") {
            std::string on, off;
            std::getline(in, on, '\t');
            std::getline(in, off);
            Control sim(atoi(argv[1]));
            std::mt19937 dice(7);
            std::uniform_int_distribution<int> wait(150, 250);
            std::vector<double> ms;
            int lost = 0;
            for (int i = 0; i < amount; ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(wait(dice)));
                p.take();
                const int64_t sent = now();
                sim.send(on);
                std::this_thread::sleep_for(std::chrono::milliseconds(150));
                double found = -1;
                for (const Chunk& c : p.take()) {
                    for (size_t k = 0; k < c.left.size() && found < 0; ++k) {
                        const int64_t t = c.at + (int64_t)(k * 1000000000LL / p.rate);
                        if (t >= sent && std::fabs(c.left[k]) > kSilence) found = (t - sent) / 1e6;
                    }
                    if (found >= 0) break;
                }
                if (found < 0) ++lost; else ms.push_back(found);
                sim.send(off);
            }
            report("notes", ms, lost);
        } else if (mode == "onsets") {
            std::this_thread::sleep_for(std::chrono::duration<double>(amount));
            uint64_t quiet = 0;
            printf("{\"what\":\"onsets\",\"at\":[");
            const char* comma = "";
            for (const Chunk& c : p.take()) {
                uint64_t n = c.position;
                for (const float x : c.left) {
                    const bool on = std::fabs(x) > 0.02f;   // more than a resampler rings before an edge
                    if (on && quiet > p.rate / 20) { printf("%s%llu", comma, (unsigned long long)n); comma = ","; }
                    quiet = on ? 0 : quiet + 1;
                    ++n;
                }
            }
            printf("]");
        } else {
            std::this_thread::sleep_for(std::chrono::duration<double>(amount));
            double hz = 0;
            in >> hz;
            // A sine follows from its last two samples; where it does not, it is broken.
            const double k = 2 * std::cos(2 * M_PI * hz / std::max(1u, p.rate.load()));
            double a = 0, b = 0, peak = 0;
            uint64_t n = 0, silent = 0, run = 0, breaks = 0, last = 0, skipped = 0, next = 0;
            for (const Chunk& c : p.take()) {
                if (next && c.position != next) ++skipped;
                next = c.position + c.left.size();
                for (const float x : c.left) {
                    peak = std::max(peak, (double)std::fabs(x));
                    run = x == 0 ? run + 1 : 0;       // one alone is the sine at zero
                    silent += run == 4 ? 4 : run > 4;
                    if (n > 2 && std::fabs(x - (k * b - a)) > 0.02 * peak && n - last > 200) { ++breaks; last = n; }
                    a = b; b = x; ++n;
                }
            }
            printf("{\"what\":\"tone\",\"samples\":%llu,\"silent\":%llu,\"breaks\":%llu,\"skipped\":%llu,\"peak\":%.3f",
                   (unsigned long long)n, (unsigned long long)silent, (unsigned long long)breaks, (unsigned long long)skipped, peak);
        }
        printf(",\"rate\":%u,\"quantum\":%u}\n", p.rate.load(), p.quantum.load());
        fflush(stdout);
    }
    _exit(0);
}
