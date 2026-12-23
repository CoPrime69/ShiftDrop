// The Win32 side of platform/AudioOutput.h: XAudio2 plays the pieces.
#include "platform/AudioOutput.h"
#include "Log.h"

#include <windows.h>
#include <xaudio2.h>

#include <algorithm>
#include <deque>

namespace sd::platform
{
    namespace
    {
        using CreateFn = HRESULT(WINAPI*)(IXAudio2**, UINT32, XAUDIO2_PROCESSOR);

        class XAudioOutput final : public AudioOutput
        {
        public:
            explicit XAudioOutput(int rate)
            {
                // XAudio2 2.9 ships with Windows 10 and later; loaded here so a PC without it still runs
                // (the editor then previews without sound).
                m_dll = LoadLibraryExW(L"xaudio2_9.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
                const auto create = m_dll ? reinterpret_cast<CreateFn>(GetProcAddress(m_dll, "XAudio2Create")) : nullptr;
                if (create && SUCCEEDED(create(&m_xaudio, 0, XAUDIO2_DEFAULT_PROCESSOR)) &&
                    SUCCEEDED(m_xaudio->CreateMasteringVoice(&m_master, XAUDIO2_DEFAULT_CHANNELS, XAUDIO2_DEFAULT_SAMPLERATE, 0, nullptr, nullptr,
                                                             AudioCategory_Media)))
                {
                    WAVEFORMATEX format{};
                    format.wFormatTag = WAVE_FORMAT_PCM;
                    format.nChannels = 2;
                    format.nSamplesPerSec = static_cast<DWORD>(rate);
                    format.wBitsPerSample = 16;
                    format.nBlockAlign = 4;
                    format.nAvgBytesPerSec = static_cast<DWORD>(rate) * 4;
                    if (FAILED(m_xaudio->CreateSourceVoice(&m_source, &format)))
                        m_source = nullptr;
                }
                if (!m_source)
                    log::Warn(L"media editor: no sound device (XAudio2); playback moves the playhead without sound");
            }
            ~XAudioOutput() override
            {
                // Destroying a voice waits for XAudio2 to stop reading its buffers.
                if (m_source)
                    m_source->DestroyVoice();
                if (m_master)
                    m_master->DestroyVoice();
                if (m_xaudio)
                    m_xaudio->Release();
                if (m_dll)
                    FreeLibrary(m_dll);
            }
            XAudioOutput(const XAudioOutput&) = delete;
            XAudioOutput& operator=(const XAudioOutput&) = delete;
            bool HasDevice() const { return m_source != nullptr; }

            bool Submit(std::vector<int16_t> pcm) override
            {
                ReleasePlayed();
                m_queued.push_back({ m_nextBuffer++, 0, std::move(pcm) });
                const auto& buffer = m_queued.back();
                XAUDIO2_BUFFER xb{};
                xb.AudioBytes = static_cast<UINT32>(buffer.pcm.size() * sizeof(int16_t));
                xb.pAudioData = reinterpret_cast<const BYTE*>(buffer.pcm.data());
                xb.pContext = reinterpret_cast<void*>(buffer.id);
                if (FAILED(m_source->SubmitSourceBuffer(&xb)))
                {
                    m_queued.pop_back();
                    return false;
                }
                return true;
            }
            void Start() override { m_source->Start(); }
            void Stop() override
            {
                m_source->Stop();
                m_source->FlushSourceBuffers();
                // XAudio2 lets go of flushed buffers on its next pass; until then they are kept.
                const ULONGLONG now = GetTickCount64();
                for (auto& b : m_queued)
                {
                    b.retiredAt = now;
                    m_retired.push_back(std::move(b));
                }
                m_queued.clear();
                ReleasePlayed();
            }
            uint64_t Played() const override
            {
                XAUDIO2_VOICE_STATE state{};
                m_source->GetState(&state);
                return state.SamplesPlayed;
            }

        private:
            // Frees buffers XAudio2 has finished with.
            void ReleasePlayed()
            {
                const ULONGLONG now = GetTickCount64();
                while (!m_retired.empty() && now - m_retired.front().retiredAt > 250)
                    m_retired.pop_front();
                if (!m_source || m_queued.empty())
                    return;
                // Buffers before the one XAudio2 is playing are finished; with none queued, all are.
                XAUDIO2_VOICE_STATE state{};
                m_source->GetState(&state);
                const auto current = reinterpret_cast<uint64_t>(state.pCurrentBufferContext);
                if (state.BuffersQueued == 0)
                {
                    m_queued.clear();
                    return;
                }
                const auto it = std::find_if(m_queued.begin(), m_queued.end(), [current](const Buffer& b) { return b.id == current; });
                if (it != m_queued.end())
                    m_queued.erase(m_queued.begin(), it);
            }

            struct Buffer
            {
                uint64_t id = 0;              // XAudio2's buffer context, to tell which one it is playing
                ULONGLONG retiredAt = 0;      // flushed by Stop at this tick
                std::vector<int16_t> pcm;
            };
            std::deque<Buffer> m_queued;      // submitted, oldest first
            std::deque<Buffer> m_retired;     // flushed; freed after a grace period (XAudio2 lets go on its next pass)
            uint64_t m_nextBuffer = 1;

            HMODULE m_dll = nullptr;
            IXAudio2* m_xaudio = nullptr;
            IXAudio2MasteringVoice* m_master = nullptr;
            IXAudio2SourceVoice* m_source = nullptr;
        };
    }

    std::unique_ptr<AudioOutput> OpenAudioOutput(int rate)
    {
        auto output = std::make_unique<XAudioOutput>(rate);
        return output->HasDevice() ? std::move(output) : nullptr;
    }
}
