// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/**
 * @file RtDevice.hpp
 * @brief A stereo 16-bit RtAudio stream on a device by its name: what
 *        PcAudioOutput and PcAudioInput open alike.
 */

#include <RtAudio.h>

#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

struct RtDevice {
    std::unique_ptr<RtAudio> rt;
    std::string  name;
    uint32_t     rate   = 0;   ///< the one the device prefers
    unsigned int frames = 0;   ///< in: as asked for, at 48 kHz; out: as it opened

    /// Open the device RtAudio calls @p wanted ("" = its default); start() is
    /// to follow. RtAudio numbers devices per instance, so the name is looked
    /// up in the one that opens it.
    bool open(bool isOut, const std::string& wanted, uint32_t engineRate, uint32_t askedFrames,
              RtAudioCallback callback, void* user, RtAudioErrorCallback onError = nullptr,
              int realtimePriority = 0)
    {
        tag_ = isOut ? "[Audio]" : "[AudioIn]";
        rt = std::make_unique<RtAudio>(RtAudio::UNSPECIFIED, std::move(onError));
        const auto ids = rt->getDeviceIds();   // first: the one call that probes the devices
        const unsigned int byDefault = isOut ? rt->getDefaultOutputDevice() : rt->getDefaultInputDevice();
        RtAudio::DeviceInfo device;
        std::vector<std::string> lines;
        for (unsigned int id : ids) {
            const RtAudio::DeviceInfo info = rt->getDeviceInfo(id);
            const unsigned int channels = isOut ? info.outputChannels : info.inputChannels;
            if (channels == 0) continue;
            lines.push_back(info.name + " (" + std::to_string(channels) + " ch, " +
                            std::to_string(info.preferredSampleRate) + " Hz" + (id == byDefault ? ", default)" : ")"));
            if (channels >= 2 && device.ID == 0 && (wanted.empty() ? id == byDefault : info.name == wanted))
                device = info;
        }
        logWhenNew(isOut, lines);
        if (device.ID == 0) {
            printf("%s No stereo device %s\n", tag_, wanted.empty() ? "to follow" : ("'" + wanted + "'").c_str());
            close();
            return false;
        }

        name   = device.name;
        rate   = device.preferredSampleRate > 0 ? device.preferredSampleRate : engineRate;
        // The same time per device buffer at every rate from 48 kHz up.
        frames = rate > 48000 ? static_cast<unsigned int>(uint64_t(askedFrames) * rate / 48000) : askedFrames;
        RtAudio::StreamParameters params;
        params.deviceId  = device.ID;
        params.nChannels = 2;
        RtAudio::StreamOptions options;
        options.flags = RTAUDIO_MINIMIZE_LATENCY;
        if (realtimePriority) {
            options.flags |= RTAUDIO_SCHEDULE_REALTIME;
            options.priority = realtimePriority;
        }
        return check(rt->openStream(isOut ? &params : nullptr, isOut ? nullptr : &params, RTAUDIO_SINT16, rate,
                                    &frames, callback, user, &options), "open");
    }

    bool start() { return check(rt->startStream(), "start"); }

    /// Aborted, not stopped: a device that is gone never drains.
    void close()
    {
        if (!rt) return;
        if (rt->isStreamRunning()) rt->abortStream();
        if (rt->isStreamOpen()) rt->closeStream();
        rt.reset();
        name.clear();
    }

private:
    const char* tag_ = "";

    bool check(RtAudioErrorType err, const char* what)
    {
        if (err == RTAUDIO_NO_ERROR) return true;
        printf("%s Failed to %s '%s': %s\n", tag_, what, name.c_str(), rt->getErrorText().c_str());
        close();
        return false;
    }

    void logWhenNew(bool isOut, const std::vector<std::string>& lines) const
    {
        static std::vector<std::string> s_last[2];
        if (lines == s_last[isOut]) return;
        s_last[isOut] = lines;
        printf("%s %zu %s devices:\n", tag_, lines.size(), isOut ? "output" : "input");
        for (const auto& line : lines) printf("  %s\n", line.c_str());
    }
};
