#include "xaudio_sink.h"

#include "shell_pcm.h"

#include <windows.h>
#include <xaudio2.h>

#include <utility>

using pcman::win::kPrebufferSamples;
using pcman::win::kSampleRate;

XAudioSink::~XAudioSink() {
    if (voice_) voice_->DestroyVoice();  // waits until the audio thread is done with the buffers
    if (master_) master_->DestroyVoice();
    if (engine_) engine_->Release();
    pending_.clear();
    if (com_) CoUninitialize();
}

bool XAudioSink::init(std::wstring& error) {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    com_ = SUCCEEDED(com);  // RPC_E_CHANGED_MODE: COM is already up in another mode; fine, no uninit
    if (FAILED(XAudio2Create(&engine_, 0, XAUDIO2_DEFAULT_PROCESSOR))) {
        engine_ = nullptr;
        error = L"XAudio2 cannot start.";
        return false;
    }
    if (FAILED(engine_->CreateMasteringVoice(&master_))) {
        master_ = nullptr;
        error = L"There is no audio output device.";
        return false;
    }
    WAVEFORMATEX format = {};
    format.wFormatTag = WAVE_FORMAT_PCM;
    format.nChannels = 1;
    format.nSamplesPerSec = kSampleRate;
    format.wBitsPerSample = 16;
    format.nBlockAlign = 2;
    format.nAvgBytesPerSec = kSampleRate * 2;
    if (FAILED(engine_->CreateSourceVoice(&voice_, &format))) {
        voice_ = nullptr;
        error = L"Cannot create the sound voice.";
        return false;
    }
    voice_->SetVolume(muted_ ? 0.0f : 1.0f);
    return true;
}

std::uint32_t XAudioSink::reclaim() {
    XAUDIO2_VOICE_STATE state = {};
    voice_->GetState(&state, XAUDIO2_VOICE_NOSAMPLESPLAYED);
    while (pending_.size() > state.BuffersQueued) pending_.pop_front();  // finished (or flushed)
    return state.BuffersQueued;
}

void XAudioSink::queue(std::vector<std::int16_t>&& samples) {
    if (samples.empty()) return;
    pending_.push_back(std::move(samples));  // the vector's memory does not move inside the deque
    const std::vector<std::int16_t>& kept = pending_.back();
    XAUDIO2_BUFFER buffer = {};
    buffer.AudioBytes = static_cast<UINT32>(kept.size() * sizeof(std::int16_t));
    buffer.pAudioData = reinterpret_cast<const BYTE*>(kept.data());
    if (FAILED(voice_->SubmitSourceBuffer(&buffer))) {
        pending_.pop_back();
        return;
    }
    if (!started_) {
        voice_->Start(0);
        started_ = true;
    }
}

void XAudioSink::submit(std::span<const std::int16_t> samples) {
    if (!voice_ || samples.empty()) return;
    const std::uint32_t queued = reclaim();
    if (queued == 0) queue(std::vector<std::int16_t>(kPrebufferSamples, 0));  // start, flush or underrun
    else if (queued > kMaxQueued) return;                                      // audio is running behind
    queue(std::vector<std::int16_t>(samples.begin(), samples.end()));
}

void XAudioSink::set_muted(bool muted) {
    muted_ = muted;
    if (voice_) voice_->SetVolume(muted ? 0.0f : 1.0f);
}

void XAudioSink::flush() {
    if (!voice_) return;
    voice_->Stop(0);
    voice_->FlushSourceBuffers();  // pending_ is freed by reclaim() once XAudio2 gives the buffers back
    started_ = false;
}
