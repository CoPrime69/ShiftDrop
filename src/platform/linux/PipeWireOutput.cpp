// The Linux side of platform/AudioOutput.h: PipeWire, which every current desktop plays its sound with, takes
// the pieces from a queue on a thread of its own.
#include "platform/AudioOutput.h"
#include "Log.h"
#include "Utf.h"

#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <deque>
#include <mutex>

namespace sd::platform
{
    namespace
    {
        constexpr uint32_t kFrame = 2 * sizeof(int16_t);   // both channels

        class PipeWireOutput final : public AudioOutput
        {
        public:
            ~PipeWireOutput() override
            {
                if (m_loop)
                    pw_thread_loop_stop(m_loop);
                if (m_stream)
                    pw_stream_destroy(m_stream);
                if (m_loop)
                    pw_thread_loop_destroy(m_loop);
            }

            bool Open(int rate)
            {
                static const bool ready = (pw_init(nullptr, nullptr), true);
                (void)ready;
                m_loop = pw_thread_loop_new("shiftdrop-sound", nullptr);
                if (!m_loop)
                    return false;
                static const pw_stream_events events = [] {
                    pw_stream_events e{};
                    e.version = PW_VERSION_STREAM_EVENTS;
                    e.process = [](void* self) { static_cast<PipeWireOutput*>(self)->Process(); };
                    e.state_changed = [](void* self, pw_stream_state, pw_stream_state state, const char*) {
                        auto& output = *static_cast<PipeWireOutput*>(self);
                        output.m_state = state;
                        pw_thread_loop_signal(output.m_loop, false);
                    };
                    return e;
                }();
                auto* properties = pw_properties_new(PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY, "Playback", PW_KEY_MEDIA_ROLE, "Movie", nullptr);
                m_stream = pw_stream_new_simple(pw_thread_loop_get_loop(m_loop), "ShiftDrop", properties, &events, this);
                if (!m_stream || pw_thread_loop_start(m_loop) < 0)
                    return false;
                uint8_t bytes[1024];
                spa_pod_builder builder{};
                spa_pod_builder_init(&builder, bytes, sizeof(bytes));
                spa_audio_info_raw format{};
                format.format = SPA_AUDIO_FORMAT_S16;
                format.channels = 2;
                format.rate = static_cast<uint32_t>(rate);
                format.position[0] = SPA_AUDIO_CHANNEL_FL;
                format.position[1] = SPA_AUDIO_CHANNEL_FR;
                const spa_pod* parameters[] = { spa_format_audio_raw_build(&builder, SPA_PARAM_EnumFormat, &format) };
                pw_thread_loop_lock(m_loop);
                const auto flags = static_cast<pw_stream_flags>(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS | PW_STREAM_FLAG_INACTIVE);
                bool open = pw_stream_connect(m_stream, PW_DIRECTION_OUTPUT, PW_ID_ANY, flags, parameters, 1) == 0;
                // Until it is known whether anything takes the sound: no service, or no device, says so soon.
                for (int waits = 0; open && m_state != PW_STREAM_STATE_PAUSED && m_state != PW_STREAM_STATE_STREAMING && m_state != PW_STREAM_STATE_ERROR && waits < 2; ++waits)
                    pw_thread_loop_timed_wait(m_loop, 1);
                open = open && (m_state == PW_STREAM_STATE_PAUSED || m_state == PW_STREAM_STATE_STREAMING);
                pw_thread_loop_unlock(m_loop);
                return open;
            }

            bool Submit(std::vector<int16_t> pcm) override
            {
                const std::scoped_lock lock(m_lock);
                m_queued.push_back(std::move(pcm));
                return true;
            }
            void Start() override { Run(true); }
            void Stop() override
            {
                Run(false);
                const std::scoped_lock lock(m_lock);
                m_queued.clear();
                m_at = 0;
            }
            uint64_t Played() const override { return m_played; }

        private:
            void Run(bool on)
            {
                pw_thread_loop_lock(m_loop);
                pw_stream_set_active(m_stream, on);
                if (!on)
                    pw_stream_flush(m_stream, false);   // once it is paused, as PipeWire asks
                pw_thread_loop_unlock(m_loop);
            }

            // On PipeWire's thread: the next buffer's worth of what is waiting, then silence.
            void Process()
            {
                pw_buffer* buffer = pw_stream_dequeue_buffer(m_stream);
                if (!buffer)
                    return;
                spa_data& data = buffer->buffer->datas[0];
                if (!data.data)
                {
                    pw_stream_queue_buffer(m_stream, buffer);
                    return;
                }
                uint32_t frames = data.maxsize / kFrame, filled = 0;
                if (buffer->requested)
                    frames = std::min(frames, static_cast<uint32_t>(buffer->requested));
                auto* to = static_cast<uint8_t*>(data.data);
                {
                    const std::scoped_lock lock(m_lock);
                    while (filled < frames && !m_queued.empty())
                    {
                        const auto& piece = m_queued.front();
                        const size_t left = piece.size() / 2 - m_at;
                        const auto take = static_cast<uint32_t>(std::min<size_t>(left, frames - filled));
                        std::memcpy(to + static_cast<size_t>(filled) * kFrame, piece.data() + m_at * 2, static_cast<size_t>(take) * kFrame);
                        filled += take;
                        m_at += take;
                        if (m_at >= piece.size() / 2)
                        {
                            m_queued.pop_front();
                            m_at = 0;
                        }
                    }
                }
                std::memset(to + static_cast<size_t>(filled) * kFrame, 0, static_cast<size_t>(frames - filled) * kFrame);
                data.chunk->offset = 0;
                data.chunk->stride = static_cast<int32_t>(kFrame);
                data.chunk->size = frames * kFrame;
                m_played += filled;
                pw_stream_queue_buffer(m_stream, buffer);
            }

            pw_thread_loop* m_loop = nullptr;
            pw_stream* m_stream = nullptr;
            std::atomic<pw_stream_state> m_state = PW_STREAM_STATE_UNCONNECTED;

            std::mutex m_lock;
            std::deque<std::vector<int16_t>> m_queued;
            size_t m_at = 0;   // frames of the first one already taken
            std::atomic<uint64_t> m_played = 0;
        };
    }

    std::unique_ptr<AudioOutput> OpenAudioOutput(int rate)
    {
        auto output = std::make_unique<PipeWireOutput>();
        if (output->Open(rate))
            return output;
        log::Warn(L"media editor: no sound (PipeWire); playback moves the playhead without it");
        return nullptr;
    }
}
