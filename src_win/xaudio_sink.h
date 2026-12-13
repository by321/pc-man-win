// xaudio_sink.h - plays the per-tick samples through XAudio2.   (WINDOWS ONLY, not built here)
//
// One source voice, 44,100 Hz 16-bit mono. Every submit() copies one tick's samples and queues them.
// A short silence is queued first (when the queue is empty: at the start, after flush(), after an
// underrun) so that the jitter of the tick timing (about +-5 ms) does not make the sound stutter;
// the sound is therefore about one tick (55 ms) behind the picture. If the queue grows more than
// kMaxQueued buffers (the audio clock runs slower than the tick clock) the new samples are dropped.
// Mute sets the voice volume to 0, so the stream keeps its timing. Plan 5.2.
#pragma once

#include <cstdint>
#include <deque>
#include <span>
#include <string>
#include <vector>

#include "shell_pcm.h"

struct IXAudio2;
struct IXAudio2MasteringVoice;
struct IXAudio2SourceVoice;

class XAudioSink final : public pcman::win::AudioSink {
public:
    XAudioSink() = default;
    ~XAudioSink() override;
    XAudioSink(const XAudioSink&) = delete;
    XAudioSink& operator=(const XAudioSink&) = delete;

    // False (with a message) when there is no audio device or XAudio2 cannot start.
    bool init(std::wstring& error);

    void submit(std::span<const std::int16_t> samples) override;
    void set_muted(bool muted) override;
    void flush() override;  // stop and drop everything queued

private:
    void queue(std::vector<std::int16_t>&& samples);
    std::uint32_t reclaim();  // frees the buffers XAudio2 has finished with; returns how many are queued

    static constexpr std::uint32_t kMaxQueued = 8;

    IXAudio2* engine_ = nullptr;
    IXAudio2MasteringVoice* master_ = nullptr;
    IXAudio2SourceVoice* voice_ = nullptr;
    std::deque<std::vector<std::int16_t>> pending_;  // buffers XAudio2 may still read, oldest first
    bool started_ = false;
    bool muted_ = false;
    bool com_ = false;
};
