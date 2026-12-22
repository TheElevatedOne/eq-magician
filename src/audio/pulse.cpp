// PulseAudio backend (also works against pipewire-pulse). Channels are mapped by index
// (PA_STREAM_NO_REMAP_CHANNELS | PA_STREAM_NO_REMIX_CHANNELS) so channel N reaches device channel N.
#include <pulse/pulseaudio.h>

#include <cstring>

#include "audio.hpp"

namespace eqm::audio {

namespace {

class Connection {
public:
    ~Connection() { close(); }

    bool open(std::string& err) {
        ml_ = pa_threaded_mainloop_new();
        if (!ml_) {
            err = "PulseAudio: cannot create a main loop";
            return false;
        }
        ctx_ = pa_context_new(pa_threaded_mainloop_get_api(ml_), "EQ Magician");
        pa_context_set_state_callback(
            ctx_, [](pa_context*, void* d) { pa_threaded_mainloop_signal(static_cast<pa_threaded_mainloop*>(d), 0); },
            ml_);
        if (pa_context_connect(ctx_, nullptr, PA_CONTEXT_NOAUTOSPAWN, nullptr) < 0) {
            err = std::string("PulseAudio: ") + pa_strerror(pa_context_errno(ctx_));
            return false;
        }
        pa_threaded_mainloop_lock(ml_);
        if (pa_threaded_mainloop_start(ml_) < 0) {
            pa_threaded_mainloop_unlock(ml_);
            err = "PulseAudio: cannot start the main loop";
            return false;
        }
        for (;;) {
            pa_context_state_t st = pa_context_get_state(ctx_);
            if (st == PA_CONTEXT_READY) break;
            if (!PA_CONTEXT_IS_GOOD(st)) {
                err = std::string("PulseAudio: ") + pa_strerror(pa_context_errno(ctx_));
                pa_threaded_mainloop_unlock(ml_);
                return false;
            }
            pa_threaded_mainloop_wait(ml_);
        }
        pa_threaded_mainloop_unlock(ml_);
        return true;
    }

    void close() {
        if (ml_) pa_threaded_mainloop_stop(ml_);
        if (ctx_) {
            pa_context_disconnect(ctx_);
            pa_context_unref(ctx_);
            ctx_ = nullptr;
        }
        if (ml_) {
            pa_threaded_mainloop_free(ml_);
            ml_ = nullptr;
        }
    }

    // Run an operation to completion with the main loop locked.
    void wait(pa_operation* op) {
        if (!op) return;
        while (pa_operation_get_state(op) == PA_OPERATION_RUNNING) pa_threaded_mainloop_wait(ml_);
        pa_operation_unref(op);
    }

    pa_threaded_mainloop* ml_ = nullptr;
    pa_context* ctx_ = nullptr;
};

struct ListState {
    pa_threaded_mainloop* ml;
    std::vector<Device>* out;
    std::string defSink, defSource;
};

class PulseStream : public Stream {
public:
    PulseStream(bool playback, int rate, int ch) : playback_(playback), rate_(rate), ch_(ch) {}
    ~PulseStream() override { stop(); }

    bool start(const std::string& device, CaptureFn cap, RenderFn ren, std::string& err) {
        cap_ = std::move(cap);
        ren_ = std::move(ren);
        if (!conn_.open(err)) return false;
        pa_sample_spec ss{PA_SAMPLE_FLOAT32NE, uint32_t(rate_), uint8_t(ch_)};
        pa_channel_map map;
        pa_channel_map_init_extend(&map, unsigned(ch_), PA_CHANNEL_MAP_AUX);
        pa_threaded_mainloop_lock(conn_.ml_);
        s_ = pa_stream_new(conn_.ctx_, playback_ ? "EQ Magician playback" : "EQ Magician capture", &ss, &map);
        if (!s_) {
            err = std::string("PulseAudio: ") + pa_strerror(pa_context_errno(conn_.ctx_));
            pa_threaded_mainloop_unlock(conn_.ml_);
            return false;
        }
        pa_stream_set_state_callback(
            s_, [](pa_stream*, void* d) { pa_threaded_mainloop_signal(static_cast<pa_threaded_mainloop*>(d), 0); },
            conn_.ml_);
        pa_buffer_attr attr;
        attr.maxlength = uint32_t(-1);
        attr.prebuf = uint32_t(-1);
        attr.minreq = uint32_t(-1);
        attr.tlength = uint32_t(pa_usec_to_bytes(20000, &ss));
        attr.fragsize = uint32_t(pa_usec_to_bytes(10000, &ss));
        auto flags = pa_stream_flags_t(PA_STREAM_ADJUST_LATENCY | PA_STREAM_NO_REMAP_CHANNELS | PA_STREAM_NO_REMIX_CHANNELS |
                                       PA_STREAM_DONT_MOVE);
        const char* dev = device.empty() ? nullptr : device.c_str();
        int r;
        if (playback_) {
            pa_stream_set_write_callback(
                s_, [](pa_stream* s, size_t n, void* d) { static_cast<PulseStream*>(d)->write(s, n); }, this);
            r = pa_stream_connect_playback(s_, dev, &attr, flags, nullptr, nullptr);
        } else {
            pa_stream_set_read_callback(
                s_, [](pa_stream* s, size_t, void* d) { static_cast<PulseStream*>(d)->read(s); }, this);
            r = pa_stream_connect_record(s_, dev, &attr, flags);
        }
        if (r < 0) {
            err = std::string("PulseAudio: ") + pa_strerror(pa_context_errno(conn_.ctx_));
            pa_threaded_mainloop_unlock(conn_.ml_);
            return false;
        }
        for (;;) {
            pa_stream_state_t st = pa_stream_get_state(s_);
            if (st == PA_STREAM_READY) break;
            if (!PA_STREAM_IS_GOOD(st)) {
                err = std::string("PulseAudio: cannot open ") + (dev ? dev : "the default device") + ": " +
                      pa_strerror(pa_context_errno(conn_.ctx_));
                pa_threaded_mainloop_unlock(conn_.ml_);
                return false;
            }
            pa_threaded_mainloop_wait(conn_.ml_);
        }
        pa_threaded_mainloop_unlock(conn_.ml_);
        return true;
    }

    void stop() override {
        if (!conn_.ml_) return;
        pa_threaded_mainloop_lock(conn_.ml_);
        if (s_) {
            pa_stream_set_write_callback(s_, nullptr, nullptr);
            pa_stream_set_read_callback(s_, nullptr, nullptr);
            pa_stream_disconnect(s_);
            pa_stream_unref(s_);
            s_ = nullptr;
        }
        pa_threaded_mainloop_unlock(conn_.ml_);
        conn_.close();
    }

    int channels() const override { return ch_; }
    double sampleRate() const override { return rate_; }

private:
    void write(pa_stream* s, size_t nbytes) {
        void* buf = nullptr;
        size_t n = nbytes;
        if (pa_stream_begin_write(s, &buf, &n) < 0 || !buf) return;
        size_t frames = n / (sizeof(float) * size_t(ch_));
        if (ren_)
            ren_(static_cast<float*>(buf), frames, ch_);
        else
            std::memset(buf, 0, n);
        pa_stream_write(s, buf, frames * sizeof(float) * size_t(ch_), nullptr, 0, PA_SEEK_RELATIVE);
    }

    void read(pa_stream* s) {
        while (pa_stream_readable_size(s) > 0) {
            const void* data = nullptr;
            size_t n = 0;
            if (pa_stream_peek(s, &data, &n) < 0) return;
            if (n == 0) break;
            size_t frames = n / (sizeof(float) * size_t(ch_));
            if (data) {
                if (cap_) cap_(static_cast<const float*>(data), frames, ch_);
            } else if (cap_) {
                // A hole in the stream: deliver silence to keep the timing.
                std::vector<float> z(frames * size_t(ch_), 0.0f);
                cap_(z.data(), frames, ch_);
            }
            pa_stream_drop(s);
        }
    }

    bool playback_;
    int rate_, ch_;
    Connection conn_;
    pa_stream* s_ = nullptr;
    CaptureFn cap_;
    RenderFn ren_;
};

class PulseBackend : public Backend {
public:
    std::string name() const override { return "pulse"; }

    std::vector<Device> devices(std::string& err) override {
        std::vector<Device> out;
        Connection c;
        if (!c.open(err)) return out;
        out.push_back({"", "Default output", 2, false, false, false});
        out.push_back({"", "Default input", 2, true, false, false});
        ListState st{c.ml_, &out, {}, {}};
        pa_threaded_mainloop_lock(c.ml_);
        c.wait(pa_context_get_server_info(
            c.ctx_,
            [](pa_context*, const pa_server_info* i, void* d) {
                auto* s = static_cast<ListState*>(d);
                if (i) {
                    s->defSink = i->default_sink_name ? i->default_sink_name : "";
                    s->defSource = i->default_source_name ? i->default_source_name : "";
                }
                pa_threaded_mainloop_signal(s->ml, 0);
            },
            &st));
        c.wait(pa_context_get_sink_info_list(
            c.ctx_,
            [](pa_context*, const pa_sink_info* i, int eol, void* d) {
                auto* s = static_cast<ListState*>(d);
                if (eol || !i) {
                    pa_threaded_mainloop_signal(s->ml, 0);
                    return;
                }
                s->out->push_back({i->name, i->description ? i->description : i->name, int(i->channel_map.channels),
                                   false, s->defSink == i->name, false});
            },
            &st));
        c.wait(pa_context_get_source_info_list(
            c.ctx_,
            [](pa_context*, const pa_source_info* i, int eol, void* d) {
                auto* s = static_cast<ListState*>(d);
                if (eol || !i) {
                    pa_threaded_mainloop_signal(s->ml, 0);
                    return;
                }
                bool mon = i->monitor_of_sink != PA_INVALID_INDEX;
                s->out->push_back({i->name, i->description ? i->description : i->name, int(i->channel_map.channels),
                                   true, s->defSource == i->name, mon});
            },
            &st));
        pa_threaded_mainloop_unlock(c.ml_);
        for (auto& d : out)
            if (d.id.empty())
                for (const auto& o : out)
                    if (!o.id.empty() && o.isDefault && o.input == d.input) d.channels = o.channels;
        return out;
    }

    std::unique_ptr<Stream> openCapture(const std::string& device, int rate, int channels, CaptureFn fn,
                                        std::string& err) override {
        auto s = std::make_unique<PulseStream>(false, rate, channels);
        if (!s->start(device, std::move(fn), nullptr, err)) return nullptr;
        return s;
    }

    std::unique_ptr<Stream> openPlayback(const std::string& device, int rate, int channels, RenderFn fn,
                                         std::string& err) override {
        auto s = std::make_unique<PulseStream>(true, rate, channels);
        if (!s->start(device, nullptr, std::move(fn), err)) return nullptr;
        return s;
    }
};

}  // namespace

std::unique_ptr<Backend> makePulseBackend(std::string& err) {
    Connection c;
    if (!c.open(err)) return nullptr;
    return std::make_unique<PulseBackend>();
}

}  // namespace eqm::audio
