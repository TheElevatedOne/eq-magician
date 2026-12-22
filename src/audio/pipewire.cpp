// Native PipeWire backend: devices from the registry (sinks, sources, sink monitors), streams with
// pw_stream on their own thread loop, channels linked one to one (stream.dont-remix).
#include <pipewire/extensions/metadata.h>
#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>
#include <spa/param/audio/raw-json.h>
#include <spa/utils/json.h>
#include <spa/utils/result.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <map>
#include <mutex>

#include "audio.hpp"

namespace eqm::audio {

namespace {

void ensureInit() {
    static std::once_flag once;
    std::call_once(once, [] { pw_init(nullptr, nullptr); });
}

const char* kMonitorPrefix = "monitor:";

struct NodeInfo {
    uint32_t id = 0;
    std::string name, desc, mediaClass, position;
    int channels = 0;
    pw_proxy* proxy = nullptr;
    spa_hook listener{};
};

struct Enumerator {
    pw_main_loop* loop = nullptr;
    pw_context* context = nullptr;
    pw_core* core = nullptr;
    pw_registry* registry = nullptr;
    spa_hook coreListener{}, registryListener{}, metaListener{};
    pw_proxy* metadata = nullptr;
    std::vector<std::unique_ptr<NodeInfo>> nodes;
    std::string defSink, defSource;
    int syncSeq = 0, phase = 0;
    std::string error;
};

std::string jsonName(const char* value) {
    // Metadata values look like {"name":"alsa_output..."}.
    if (!value) return {};
    spa_json it[2];
    spa_json_init(&it[0], value, strlen(value));
    if (spa_json_enter_object(&it[0], &it[1]) <= 0) return {};
    char key[64];
    while (spa_json_get_string(&it[1], key, sizeof key) > 0) {
        char v[512];
        if (strcmp(key, "name") == 0) {
            if (spa_json_get_string(&it[1], v, sizeof v) > 0) return v;
            return {};
        }
        const char* skip;
        if (spa_json_next(&it[1], &skip) <= 0) break;
    }
    return {};
}

void nodeInfo(void* data, const pw_node_info* info) {
    auto* n = static_cast<NodeInfo*>(data);
    if (!info->props) return;
    if (const char* c = spa_dict_lookup(info->props, "audio.channels")) n->channels = atoi(c);
    if (const char* p = spa_dict_lookup(info->props, "audio.position")) n->position = p;
    if (const char* d = spa_dict_lookup(info->props, PW_KEY_NODE_DESCRIPTION)) n->desc = d;
}

const pw_node_events kNodeEvents = [] {
    pw_node_events e{};
    e.version = PW_VERSION_NODE_EVENTS;
    e.info = nodeInfo;
    return e;
}();

int metaProperty(void* data, uint32_t, const char* key, const char*, const char* value) {
    auto* e = static_cast<Enumerator*>(data);
    if (!key) return 0;
    if (strcmp(key, "default.audio.sink") == 0) e->defSink = jsonName(value);
    if (strcmp(key, "default.audio.source") == 0) e->defSource = jsonName(value);
    return 0;
}

const pw_metadata_events kMetaEvents = [] {
    pw_metadata_events e{};
    e.version = PW_VERSION_METADATA_EVENTS;
    e.property = metaProperty;
    return e;
}();

void registryGlobal(void* data, uint32_t id, uint32_t, const char* type, uint32_t, const spa_dict* props) {
    auto* e = static_cast<Enumerator*>(data);
    if (!props) return;
    if (strcmp(type, PW_TYPE_INTERFACE_Node) == 0) {
        const char* mc = spa_dict_lookup(props, PW_KEY_MEDIA_CLASS);
        if (!mc) return;
        std::string cls = mc;
        bool audio = cls.rfind("Audio/Sink", 0) == 0 || cls.rfind("Audio/Source", 0) == 0 || cls.rfind("Audio/Duplex", 0) == 0;
        if (!audio || cls.find("/Internal") != std::string::npos) return;
        auto n = std::make_unique<NodeInfo>();
        n->id = id;
        n->mediaClass = cls;
        if (const char* v = spa_dict_lookup(props, PW_KEY_NODE_NAME)) n->name = v;
        if (const char* v = spa_dict_lookup(props, PW_KEY_NODE_DESCRIPTION)) n->desc = v;
        if (n->name.empty()) return;
        n->proxy = static_cast<pw_proxy*>(pw_registry_bind(e->registry, id, type, PW_VERSION_NODE, 0));
        if (n->proxy) pw_node_add_listener(reinterpret_cast<pw_node*>(n->proxy), &n->listener, &kNodeEvents, n.get());
        e->nodes.push_back(std::move(n));
    } else if (strcmp(type, PW_TYPE_INTERFACE_Metadata) == 0 && !e->metadata) {
        const char* name = spa_dict_lookup(props, PW_KEY_METADATA_NAME);
        if (!name || strcmp(name, "default") != 0) return;
        e->metadata = static_cast<pw_proxy*>(pw_registry_bind(e->registry, id, type, PW_VERSION_METADATA, 0));
        if (e->metadata)
            pw_metadata_add_listener(reinterpret_cast<pw_metadata*>(e->metadata), &e->metaListener, &kMetaEvents, e);
    }
}

const pw_registry_events kRegistryEvents = [] {
    pw_registry_events e{};
    e.version = PW_VERSION_REGISTRY_EVENTS;
    e.global = registryGlobal;
    return e;
}();

void coreDone(void* data, uint32_t id, int seq) {
    auto* e = static_cast<Enumerator*>(data);
    if (id != PW_ID_CORE || seq != e->syncSeq) return;
    if (e->phase == 0) {
        // Globals are in and the binds are sent; one more round trip for the node infos.
        e->phase = 1;
        e->syncSeq = pw_core_sync(e->core, PW_ID_CORE, e->syncSeq);
    } else {
        pw_main_loop_quit(e->loop);
    }
}

void coreError(void* data, uint32_t id, int, int res, const char* message) {
    auto* e = static_cast<Enumerator*>(data);
    if (id == PW_ID_CORE) {
        e->error = std::string("PipeWire: ") + (message ? message : spa_strerror(res));
        pw_main_loop_quit(e->loop);
    }
}

const pw_core_events kCoreEvents = [] {
    pw_core_events e{};
    e.version = PW_VERSION_CORE_EVENTS;
    e.done = coreDone;
    e.error = coreError;
    return e;
}();

struct NodeCache {
    std::mutex m;
    std::map<std::string, std::string> positions;  // node.name -> audio.position
    std::string defSink, defSource;
};

class PwStream : public Stream {
public:
    PwStream(bool playback, int rate, int ch) : playback_(playback), rate_(rate), ch_(ch) {}
    ~PwStream() override { stop(); }

    bool start(const std::string& device, const std::string& position, CaptureFn cap, RenderFn ren, std::string& err) {
        cap_ = std::move(cap);
        ren_ = std::move(ren);
        loop_ = pw_thread_loop_new(playback_ ? "eqm-playback" : "eqm-capture", nullptr);
        if (!loop_) {
            err = "PipeWire: cannot create a thread loop";
            return false;
        }
        pw_properties* props = pw_properties_new(PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY,
                                                 playback_ ? "Playback" : "Capture", PW_KEY_MEDIA_ROLE, "Production",
                                                 PW_KEY_APP_NAME, "EQ Magician", PW_KEY_NODE_NAME,
                                                 playback_ ? "eq-magician-out" : "eq-magician-in", PW_KEY_STREAM_DONT_REMIX,
                                                 "true", nullptr);
        pw_properties_setf(props, PW_KEY_NODE_LATENCY, "%u/%u", 256u, unsigned(rate_));
        pw_properties_setf(props, PW_KEY_NODE_RATE, "1/%u", unsigned(rate_));
        std::string target = device;
        if (target.rfind(kMonitorPrefix, 0) == 0) {
            target = target.substr(strlen(kMonitorPrefix));
            pw_properties_set(props, PW_KEY_STREAM_CAPTURE_SINK, "true");
        }
        if (!target.empty()) {
            pw_properties_set(props, PW_KEY_TARGET_OBJECT, target.c_str());
            pw_properties_set(props, PW_KEY_NODE_DONT_RECONNECT, "true");
        }

        static const pw_stream_events events = [] {
            pw_stream_events e{};
            e.version = PW_VERSION_STREAM_EVENTS;
            e.state_changed = [](void* d, pw_stream_state, pw_stream_state st, const char* error) {
                auto* s = static_cast<PwStream*>(d);
                s->state_ = st;
                if (error) s->error_ = error;
                pw_thread_loop_signal(s->loop_, false);
            };
            e.process = [](void* d) { static_cast<PwStream*>(d)->process(); };
            return e;
        }();

        pw_thread_loop_lock(loop_);
        stream_ = pw_stream_new_simple(pw_thread_loop_get_loop(loop_), playback_ ? "EQ Magician playback" : "EQ Magician capture",
                                       props, &events, this);
        if (!stream_) {
            pw_thread_loop_unlock(loop_);
            err = "PipeWire: cannot create a stream (is the PipeWire daemon running?)";
            return false;
        }
        uint8_t buffer[2048];
        spa_pod_builder b = SPA_POD_BUILDER_INIT(buffer, sizeof buffer);
        spa_audio_info_raw info{};
        info.format = SPA_AUDIO_FORMAT_F32;
        info.rate = uint32_t(rate_);
        info.channels = uint32_t(ch_);
        uint32_t pos[SPA_AUDIO_MAX_CHANNELS];
        uint32_t npos = 0;
        if (!position.empty() &&
            spa_audio_parse_position(position.c_str(), position.size(), pos, &npos) >= 0 && npos == uint32_t(ch_)) {
            for (uint32_t i = 0; i < npos; i++) info.position[i] = pos[i];
        } else if (ch_ == 1) {
            info.position[0] = SPA_AUDIO_CHANNEL_MONO;
        } else if (ch_ == 2) {
            info.position[0] = SPA_AUDIO_CHANNEL_FL;
            info.position[1] = SPA_AUDIO_CHANNEL_FR;
        } else {
            for (int i = 0; i < ch_ && i < int(SPA_AUDIO_MAX_CHANNELS); i++) info.position[i] = SPA_AUDIO_CHANNEL_AUX0 + uint32_t(i);
        }
        const spa_pod* params[1] = {spa_format_audio_raw_build(&b, SPA_PARAM_EnumFormat, &info)};
        int r = pw_stream_connect(stream_, playback_ ? PW_DIRECTION_OUTPUT : PW_DIRECTION_INPUT, PW_ID_ANY,
                                  pw_stream_flags(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS |
                                                  PW_STREAM_FLAG_RT_PROCESS),
                                  params, 1);
        pw_thread_loop_unlock(loop_);
        if (r < 0) {
            err = std::string("PipeWire: cannot connect the stream: ") + spa_strerror(r);
            return false;
        }
        if (pw_thread_loop_start(loop_) < 0) {
            err = "PipeWire: cannot start the thread loop";
            return false;
        }
        // Wait until it streams (or at least is linked) or fails.
        pw_thread_loop_lock(loop_);
        auto t0 = std::chrono::steady_clock::now();
        while (state_ != PW_STREAM_STATE_STREAMING && state_ != PW_STREAM_STATE_ERROR &&
               std::chrono::steady_clock::now() - t0 < std::chrono::seconds(5))
            pw_thread_loop_timed_wait(loop_, 1);
        pw_stream_state st = state_;
        pw_thread_loop_unlock(loop_);
        if (st == PW_STREAM_STATE_ERROR) {
            err = "PipeWire: " + (error_.empty() ? std::string("stream error") : error_);
            return false;
        }
        if (st != PW_STREAM_STATE_STREAMING && st != PW_STREAM_STATE_PAUSED) {
            err = "PipeWire: the stream did not connect to " + (device.empty() ? std::string("the default device") : device);
            return false;
        }
        return true;
    }

    void stop() override {
        if (!loop_) return;
        pw_thread_loop_lock(loop_);
        if (stream_) {
            pw_stream_destroy(stream_);
            stream_ = nullptr;
        }
        pw_thread_loop_unlock(loop_);
        pw_thread_loop_stop(loop_);
        pw_thread_loop_destroy(loop_);
        loop_ = nullptr;
    }

    int channels() const override { return ch_; }
    double sampleRate() const override { return rate_; }

private:
    void process() {
        pw_buffer* b = pw_stream_dequeue_buffer(stream_);
        if (!b) return;
        spa_buffer* buf = b->buffer;
        spa_data& d = buf->datas[0];
        if (d.data) {
            const uint32_t stride = uint32_t(sizeof(float)) * uint32_t(ch_);
            if (playback_) {
                uint32_t frames = d.maxsize / stride;
                if (b->requested) frames = std::min<uint32_t>(frames, uint32_t(b->requested));
                if (ren_) ren_(static_cast<float*>(d.data), frames, ch_);
                d.chunk->offset = 0;
                d.chunk->stride = int32_t(stride);
                d.chunk->size = frames * stride;
            } else if (d.chunk) {
                uint32_t off = std::min(d.chunk->offset, d.maxsize);
                uint32_t size = std::min(d.chunk->size, d.maxsize - off);
                if (cap_) cap_(reinterpret_cast<const float*>(static_cast<uint8_t*>(d.data) + off), size / stride, ch_);
            }
        }
        pw_stream_queue_buffer(stream_, b);
    }

    bool playback_;
    int rate_, ch_;
    pw_thread_loop* loop_ = nullptr;
    pw_stream* stream_ = nullptr;
    pw_stream_state state_ = PW_STREAM_STATE_UNCONNECTED;
    std::string error_;
    CaptureFn cap_;
    RenderFn ren_;
};

class PipeWireBackend : public Backend {
public:
    std::string name() const override { return "pipewire"; }

    std::vector<Device> devices(std::string& err) override {
        std::vector<Device> out;
        Enumerator e;
        e.loop = pw_main_loop_new(nullptr);
        e.context = e.loop ? pw_context_new(pw_main_loop_get_loop(e.loop), nullptr, 0) : nullptr;
        e.core = e.context ? pw_context_connect(e.context, nullptr, 0) : nullptr;
        if (!e.core) {
            err = "cannot connect to the PipeWire daemon";
            if (e.context) pw_context_destroy(e.context);
            if (e.loop) pw_main_loop_destroy(e.loop);
            return out;
        }
        pw_core_add_listener(e.core, &e.coreListener, &kCoreEvents, &e);
        e.registry = pw_core_get_registry(e.core, PW_VERSION_REGISTRY, 0);
        pw_registry_add_listener(e.registry, &e.registryListener, &kRegistryEvents, &e);
        e.syncSeq = pw_core_sync(e.core, PW_ID_CORE, 0);
        // Safety net in case the daemon never answers.
        timespec ts{2, 0};
        spa_source* timer = pw_loop_add_timer(
            pw_main_loop_get_loop(e.loop), [](void* d, uint64_t) { pw_main_loop_quit(static_cast<pw_main_loop*>(d)); },
            e.loop);
        pw_loop_update_timer(pw_main_loop_get_loop(e.loop), timer, &ts, nullptr, false);
        pw_main_loop_run(e.loop);
        pw_loop_destroy_source(pw_main_loop_get_loop(e.loop), timer);

        out.push_back({"", "Default output", 2, false, false, false});
        out.push_back({"", "Default input", 2, true, false, false});
        {
            std::lock_guard<std::mutex> lock(cache_.m);
            cache_.defSink = e.defSink;
            cache_.defSource = e.defSource;
            for (const auto& n : e.nodes) {
                if (!n->position.empty()) cache_.positions[n->name] = n->position;
                int ch = n->channels > 0 ? n->channels : 2;
                bool sink = n->mediaClass.rfind("Audio/Sink", 0) == 0 || n->mediaClass.rfind("Audio/Duplex", 0) == 0;
                bool source = n->mediaClass.rfind("Audio/Source", 0) == 0 || n->mediaClass.rfind("Audio/Duplex", 0) == 0;
                std::string desc = n->desc.empty() ? n->name : n->desc;
                if (sink) {
                    out.push_back({n->name, desc, ch, false, n->name == e.defSink, false});
                    out.push_back({kMonitorPrefix + n->name, "Monitor of " + desc, ch, true, false, true});
                    cache_.positions[kMonitorPrefix + n->name] = n->position;
                }
                if (source) out.push_back({n->name, desc, ch, true, n->name == e.defSource, false});
            }
        }
        for (auto& n : e.nodes)
            if (n->proxy) {
                spa_hook_remove(&n->listener);
                pw_proxy_destroy(n->proxy);
            }
        if (e.metadata) {
            spa_hook_remove(&e.metaListener);
            pw_proxy_destroy(e.metadata);
        }
        spa_hook_remove(&e.registryListener);
        pw_proxy_destroy(reinterpret_cast<pw_proxy*>(e.registry));
        spa_hook_remove(&e.coreListener);
        pw_core_disconnect(e.core);
        pw_context_destroy(e.context);
        pw_main_loop_destroy(e.loop);
        if (!e.error.empty()) err = e.error;
        // Default device channel counts.
        for (auto& d : out)
            if (d.id.empty())
                for (const auto& o : out)
                    if (!o.id.empty() && o.isDefault && o.input == d.input) d.channels = o.channels;
        return out;
    }

    std::unique_ptr<Stream> openCapture(const std::string& device, int rate, int channels, CaptureFn fn,
                                        std::string& err) override {
        auto s = std::make_unique<PwStream>(false, rate, channels);
        if (!s->start(device, position(device, true), std::move(fn), nullptr, err)) return nullptr;
        return s;
    }

    std::unique_ptr<Stream> openPlayback(const std::string& device, int rate, int channels, RenderFn fn,
                                         std::string& err) override {
        auto s = std::make_unique<PwStream>(true, rate, channels);
        if (!s->start(device, position(device, false), nullptr, std::move(fn), err)) return nullptr;
        return s;
    }

private:
    // Channel positions of the device, so a stream with the same channel count links one to one.
    std::string position(const std::string& device, bool input) {
        std::lock_guard<std::mutex> lock(cache_.m);
        const std::string& key = device.empty() ? (input ? cache_.defSource : cache_.defSink) : device;
        auto it = cache_.positions.find(key);
        return it == cache_.positions.end() ? std::string() : it->second;
    }
    NodeCache cache_;
};

}  // namespace

std::unique_ptr<Backend> makePipeWireBackend(std::string& err) {
    ensureInit();
    // Probe the daemon so "auto" can fall back to PulseAudio.
    pw_main_loop* loop = pw_main_loop_new(nullptr);
    pw_context* ctx = loop ? pw_context_new(pw_main_loop_get_loop(loop), nullptr, 0) : nullptr;
    pw_core* core = ctx ? pw_context_connect(ctx, nullptr, 0) : nullptr;
    bool ok = core != nullptr;
    if (core) pw_core_disconnect(core);
    if (ctx) pw_context_destroy(ctx);
    if (loop) pw_main_loop_destroy(loop);
    if (!ok) {
        err = "cannot connect to the PipeWire daemon";
        return nullptr;
    }
    auto b = std::make_unique<PipeWireBackend>();
    std::string e;
    b->devices(e);  // fills the channel position cache
    return b;
}

}  // namespace eqm::audio
