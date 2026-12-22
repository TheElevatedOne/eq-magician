// Live audio windows: SPL meter (with input calibration), signal generator and RTA.
#include <algorithm>
#include <cmath>
#include <deque>
#include <mutex>

#include "app.hpp"
#include "plot.hpp"
#include "rta.hpp"
#include "signal.hpp"
#include "textutil.hpp"
#include "widgets.hpp"

using namespace eqm;

namespace eqmgui {

namespace {

// Capture stream feeding per-channel buffers that the GUI drains on a timer.
class LiveInput {
public:
    bool start(App& app, std::string& err) {
        auto* b = app.audio(err);
        if (!b) return false;
        channels_ = std::max(1, app.settings.inputChannels);
        pending_.assign(size_t(channels_), {});
        stream_ = b->openCapture(app.settings.inputDevice, app.settings.sampleRate, channels_,
                                 [this](const float* d, size_t n, int ch) {
                                     std::lock_guard<std::mutex> l(m_);
                                     for (int c = 0; c < ch && c < channels_; c++) {
                                         auto& p = pending_[size_t(c)];
                                         for (size_t i = 0; i < n; i++) p.push_back(d[i * size_t(ch) + size_t(c)]);
                                         if (p.size() > 48000 * 4) p.erase(p.begin(), p.end() - 48000 * 4);
                                     }
                                 },
                                 err);
        return stream_ != nullptr;
    }
    std::vector<float> take(int ch) {
        std::lock_guard<std::mutex> l(m_);
        std::vector<float> out;
        if (ch >= 0 && ch < int(pending_.size())) out.swap(pending_[size_t(ch)]);
        for (auto& p : pending_) p.clear();
        return out;
    }
    void stop() {
        if (stream_) stream_->stop();
        stream_.reset();
    }
    bool running() const { return stream_ != nullptr; }
    int channels() const { return channels_; }
    ~LiveInput() { stop(); }

private:
    std::unique_ptr<audio::Stream> stream_;
    std::mutex m_;
    std::vector<std::vector<float>> pending_;
    int channels_ = 1;
};

// ------------------------------------------------------------------ SPL meter
struct SplState {
    App* app;
    GtkWidget *win, *level, *stats, *weighting, *speed, *channel, *startBtn, *unit;
    std::unique_ptr<SplMeter> meter;
    LiveInput input;
    std::unique_ptr<Plot> plot;
    std::deque<double> history;  // one value per tick
    guint timer = 0;
};

void splStop(SplState& s) {
    s.input.stop();
    if (s.timer) g_source_remove(s.timer);
    s.timer = 0;
    gtk_button_set_label(GTK_BUTTON(s.startBtn), "_Start");
}

void splConfigure(SplState& s) {
    if (!s.meter) return;
    int w = comboIndex(s.weighting);
    s.meter->setWeighting(w == 0 ? Weighting::A : w == 1 ? Weighting::C : Weighting::Z);
    s.meter->setTimeConstant(comboIndex(s.speed) == 0 ? 0.125 : 1.0);
    double cal = s.app->settings.splCalDb;
    s.meter->offsetDb = std::isnan(cal) ? 0 : cal;
    gtk_label_set_text(GTK_LABEL(s.unit), std::isnan(cal) ? "dBFS (not calibrated)" : "dB SPL");
}

void splStart(SplState& s) {
    std::string err;
    s.meter = std::make_unique<SplMeter>(s.app->settings.sampleRate);
    splConfigure(s);
    if (!s.input.start(*s.app, err)) return errorDialog(GTK_WINDOW(s.win), "Cannot open the input: " + err);
    gtk_spin_button_set_range(GTK_SPIN_BUTTON(s.channel), 1, s.input.channels());
    gtk_button_set_label(GTK_BUTTON(s.startBtn), "_Stop");
    s.history.clear();
    s.timer = g_timeout_add(100, [](gpointer d) -> gboolean {
        auto* s = static_cast<SplState*>(d);
        auto x = s->input.take(int(spinValue(s->channel)) - 1);
        s->meter->process(x.data(), x.size());
        double lv = s->meter->levelDb();
        gtk_label_set_text(GTK_LABEL(s->level), fmtNum(lv, 1).c_str());
        std::string st = "Leq " + fmtNum(s->meter->leqDb(), 1) + "   Max " + fmtNum(s->meter->maxDb(), 1) + "   Peak (Z) " +
                         fmtNum(s->meter->peakDb(), 1);
        gtk_label_set_text(GTK_LABEL(s->stats), st.c_str());
        s->history.push_back(lv);
        if (s->history.size() > 600) s->history.pop_front();
        std::vector<double> t(s->history.size()), y(s->history.begin(), s->history.end());
        for (size_t i = 0; i < t.size(); i++) t[i] = (double(i) - double(t.size())) / 10.0;
        s->plot->setX(Scale::Linear, -60, 0, "s");
        double top = std::ceil((*std::max_element(y.begin(), y.end()) + 5) / 10) * 10;
        s->plot->setY(top - 60, top, "dB");
        s->plot->setTraces({{"Level", t, y, 0x1f77b4, 1.6}});
        return G_SOURCE_CONTINUE;
    }, &s);
}

void splCalibrate(SplState& s) {
    App& app = *s.app;
    if (!s.meter || !s.input.running())
        return errorDialog(GTK_WINDOW(s.win), "Start the meter first, with the calibrator or test signal playing.");
    double uncal = s.meter->leqDb() - s.meter->offsetDb;
    std::string v = "94.0";
    if (!askText(GTK_WINDOW(s.win), "Calibrate SPL",
                 "Current reading " + fmtNum(uncal, 1) + " dBFS (" + std::string(weightingName(s.meter->weighting())) +
                     "-weighted Leq).\nEnter the true level in dB SPL (94 or 114 for a calibrator, or a reference meter's reading):",
                 v))
        return;
    double ref = std::atof(v.c_str());
    app.settings.splCalDb = ref - uncal;
    saveSettings(app.settings);
    app.updateStatusRight();
    s.meter->resetStats();
    splConfigure(s);
    infoDialog(GTK_WINDOW(s.win), "Input calibrated: offset " + fmtNum(app.settings.splCalDb, 2) +
                                      " dB. New measurements are shown in dB SPL.");
}

// ------------------------------------------------------------------ Generator
struct GenState {
    App* app;
    GtkWidget *win, *type, *freq, *level, *f1, *f2, *chBox, *playBtn, *info;
    std::vector<GtkWidget*> chans;
    std::mutex m;
    std::unique_ptr<Generator> gen;
    std::unique_ptr<audio::Stream> stream;
};

GeneratorSettings genSettings(GenState& s) {
    GeneratorSettings g;
    g.type = GenType(comboIndex(s.type));
    g.frequency = spinValue(s.freq);
    g.levelDbfs = spinValue(s.level);
    g.fStart = spinValue(s.f1);
    g.fEnd = spinValue(s.f2);
    g.channelMask = 0;
    for (size_t i = 0; i < s.chans.size(); i++)
        if (checked(s.chans[i])) g.channelMask |= 1u << i;
    return g;
}

void genUpdate(GenState& s) {
    GenType t = GenType(comboIndex(s.type));
    bool tone = t == GenType::Sine || t == GenType::Square || t == GenType::ToneBurst;
    gtk_widget_set_sensitive(s.freq, tone);
    gtk_widget_set_sensitive(s.f1, !tone);
    gtk_widget_set_sensitive(s.f2, !tone);
    const char* lv = (t == GenType::WhiteNoise || t == GenType::PinkNoise || t == GenType::PeriodicPink) ? "Level is the RMS level."
                                                                                                          : "Level is the peak level.";
    gtk_label_set_text(GTK_LABEL(s.info), lv);
    std::lock_guard<std::mutex> l(s.m);
    if (s.gen) s.gen->configure(genSettings(s));
}

void genToggle(GenState& s) {
    if (s.stream) {
        s.stream->stop();
        s.stream.reset();
        gtk_button_set_label(GTK_BUTTON(s.playBtn), "_Play");
        return;
    }
    App& app = *s.app;
    std::string err;
    auto* b = app.audio(err);
    if (!b) return errorDialog(GTK_WINDOW(s.win), "No audio backend: " + err);
    {
        std::lock_guard<std::mutex> l(s.m);
        s.gen = std::make_unique<Generator>(app.settings.sampleRate);
        s.gen->configure(genSettings(s));
    }
    s.stream = b->openPlayback(app.settings.outputDevice, app.settings.sampleRate, std::max(1, app.settings.outputChannels),
                               [&s](float* d, size_t n, int c) {
                                   std::lock_guard<std::mutex> l(s.m);
                                   s.gen->render(d, n, c);
                               },
                               err);
    if (!s.stream) return errorDialog(GTK_WINDOW(s.win), "Cannot open the output: " + err);
    gtk_button_set_label(GTK_BUTTON(s.playBtn), "_Stop");
}

// ------------------------------------------------------------------ RTA
struct RtaState {
    App* app;
    GtkWidget *win, *fft, *window, *avg, *display, *peak, *channel, *startBtn, *readout;
    std::unique_ptr<Rta> rta;
    LiveInput input;
    std::unique_ptr<Plot> plot;
    guint timer = 0;
};

RtaSettings rtaSettings(RtaState& s) {
    RtaSettings r;
    r.fftSize = size_t(std::atoi(comboText(s.fft).c_str()));
    r.window = FftWindow(comboIndex(s.window));
    int a = comboIndex(s.avg);
    r.averaging = a == 0 ? RtaAveraging::None : a == 4 ? RtaAveraging::Forever : RtaAveraging::Exponential;
    r.expFactor = a == 1 ? 0.5 : a == 2 ? 0.8 : 0.95;
    double cal = s.app->settings.splCalDb;
    r.offsetDb = std::isnan(cal) ? 0 : cal;
    return r;
}

void rtaDraw(RtaState& s) {
    if (!s.rta || s.rta->frames() == 0) return;
    int d = comboIndex(s.display);
    static const double oct[] = {0, 1.0 / 48, 1.0 / 24, 1.0 / 12, 1.0 / 6, 1.0 / 3, 1.0};
    bool bars = d >= 5;
    Smoothing sm = d == 0 ? Smoothing{SmoothingType::None, 0} : Smoothing{SmoothingType::Fraction, oct[d]};
    int ppo = d == 0 ? 192 : bars ? (d == 5 ? 3 : 1) : 96;
    double cal = s.app->settings.splCalDb;
    std::string unit = std::isnan(cal) ? "dBFS" : "dB SPL";
    std::vector<Trace> t;
    auto cur = s.rta->curve(sm, bars, false, ppo);
    if (bars) {
        // Bands at nominal centres.
        cur.f.clear();
        cur.db.clear();
        auto full = s.rta->curve(sm, true, false, 96);
        for (int k = -18; k <= 13; k += (d == 5 ? 1 : 3)) {
            double f = 1000.0 * std::pow(10.0, k / 10.0);
            if (f < 15 || f > s.app->settings.sampleRate / 2.2) continue;
            size_t i = size_t(std::lower_bound(full.f.begin(), full.f.end(), f) - full.f.begin());
            if (i >= full.f.size()) continue;
            cur.f.push_back(f);
            cur.db.push_back(full.db[i]);
        }
    }
    t.push_back({"RTA", cur.f, cur.db, 0x1f77b4, 1.4, false, false, bars ? TraceStyle::Bars : TraceStyle::Line});
    if (checked(s.peak)) {
        auto pk = s.rta->curve(sm, bars, true, bars ? 96 : ppo);
        t.push_back({"Peak hold", pk.f, pk.db, 0xe8590c, 1.0, true});
    }
    double top = std::isnan(cal) ? 0 : std::ceil((cal + 10) / 10) * 10;
    s.plot->setX(Scale::Log, 15, std::min(20000.0, s.app->settings.sampleRate / 2.0), "Hz");
    s.plot->setY(top - 120, top, unit);
    s.plot->setTraces(std::move(t));
    auto dd = s.rta->distortion();
    std::string r = "Peak " + formatFreq(dd.fundamentalHz) + " Hz at " + fmtNum(dd.fundamentalDb, 1) + " " + unit + "   THD " +
                    fmtNum(dd.thdPct, 4) + " %   THD+N " + fmtNum(dd.thdnPct, 4) + " %   ";
    for (int h = 2; h <= 5; h++) r += "H" + std::to_string(h) + " " + fmtNum(dd.harmonicDb[h], 1) + " dB  ";
    r += "  (" + std::to_string(s.rta->frames()) + " averages)";
    gtk_label_set_text(GTK_LABEL(s.readout), r.c_str());
}

void rtaStop(RtaState& s) {
    s.input.stop();
    if (s.timer) g_source_remove(s.timer);
    s.timer = 0;
    gtk_button_set_label(GTK_BUTTON(s.startBtn), "_Start");
}

void rtaStart(RtaState& s) {
    std::string err;
    s.rta = std::make_unique<Rta>(s.app->settings.sampleRate, rtaSettings(s));
    if (!s.input.start(*s.app, err)) return errorDialog(GTK_WINDOW(s.win), "Cannot open the input: " + err);
    gtk_spin_button_set_range(GTK_SPIN_BUTTON(s.channel), 1, s.input.channels());
    gtk_button_set_label(GTK_BUTTON(s.startBtn), "_Stop");
    s.timer = g_timeout_add(100, [](gpointer d) -> gboolean {
        auto* s = static_cast<RtaState*>(d);
        auto x = s->input.take(int(spinValue(s->channel)) - 1);
        if (s->rta->push(x.data(), x.size())) rtaDraw(*s);
        return G_SOURCE_CONTINUE;
    }, &s);
}

void rtaSnapshot(RtaState& s) {
    if (!s.rta || s.rta->frames() == 0) return;
    auto c = s.rta->curve({SmoothingType::Fraction, 1.0 / 48.0}, false, false, 48);
    Measurement m;
    m.name = "RTA " + nowIso().substr(11);
    m.date = nowIso();
    m.sampleRate = s.app->settings.sampleRate;
    for (size_t i = 0; i < c.f.size(); i++)
        if (c.f[i] >= 10) {
            m.frFreq.push_back(c.f[i]);
            m.frDb.push_back(c.db[i]);
        }
    m.splCalibrated = !std::isnan(s.app->settings.splCalDb);
    m.notes = "RTA snapshot (" + std::to_string(s.rta->frames()) + " averages)";
    s.app->add(std::move(m));
}

}  // namespace

void showSplMeter(App& app) {
    if (app.tools.count("spl")) return (void)gtk_window_present(GTK_WINDOW(app.tools["spl"]));
    auto* s = new SplState();
    s->app = &app;
    s->win = toolWindow(GTK_WINDOW(app.window), "SPL Meter", 520, 460);
    GtkWidget* root = vbox(8, 10);
    s->level = gtk_label_new("–");
    gtk_style_context_add_class(gtk_widget_get_style_context(s->level), "eqm-big");
    s->unit = label("");
    s->stats = label("Leq –   Max –   Peak –");
    gtk_style_context_add_class(gtk_widget_get_style_context(s->stats), "eqm-mid");
    gtk_box_pack_start(GTK_BOX(root), s->level, FALSE, FALSE, 0);
    gtk_widget_set_halign(s->unit, GTK_ALIGN_CENTER);
    gtk_widget_set_halign(s->stats, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(root), s->unit, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), s->stats, FALSE, FALSE, 0);
    GtkWidget* row = hbox(6);
    s->weighting = combo({"A-weighting", "C-weighting", "Z (flat)"}, 0);
    s->speed = combo({"Fast (125 ms)", "Slow (1 s)"}, 0);
    s->channel = spin(1, 64, 1, (app.settings.measure.inputs.empty() ? 0 : app.settings.measure.inputs[0]) + 1, 0);
    gtk_box_pack_start(GTK_BOX(row), s->weighting, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(row), s->speed, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(row), label("Input"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(row), s->channel, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), row, FALSE, FALSE, 0);
    s->plot = std::make_unique<Plot>();
    s->plot->setLegend(false);
    s->plot->setX(Scale::Linear, -60, 0, "s");
    s->plot->setY(-80, 0, "dB");
    s->plot->setMessage("Press Start to measure the input level.");
    gtk_box_pack_start(GTK_BOX(root), s->plot->widget(), TRUE, TRUE, 0);
    GtkWidget* btns = hbox(6);
    s->startBtn = button("_Start", [s] {
        if (s->input.running())
            splStop(*s);
        else
            splStart(*s);
    });
    gtk_box_pack_start(GTK_BOX(btns), s->startBtn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(btns), button("_Reset", [s] {
                           if (s->meter) s->meter->resetStats();
                       }),
                       FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(btns), button("_Calibrate…", [s] { splCalibrate(*s); }), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), btns, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(s->win), root);
    onChanged(s->weighting, [s] { splConfigure(*s); });
    onChanged(s->speed, [s] { splConfigure(*s); });
    gtk_label_set_text(GTK_LABEL(s->unit), std::isnan(app.settings.splCalDb) ? "dBFS (not calibrated)" : "dB SPL");
    registerTool(app, "spl", s->win, [s] {
        splStop(*s);
        delete s;
    });
}

void showGenerator(App& app) {
    if (app.tools.count("generator")) return (void)gtk_window_present(GTK_WINDOW(app.tools["generator"]));
    auto* s = new GenState();
    s->app = &app;
    s->win = toolWindow(GTK_WINDOW(app.window), "Signal Generator", 420, 360);
    GtkWidget* root = vbox(8, 10);
    GtkWidget* g = grid();
    s->type = combo({"Sine", "Square", "White noise", "Pink noise", "Pink periodic noise (for RTA)", "Log sweep (repeating)",
                     "Tone burst", "Silence"},
                    0);
    s->freq = spin(1, 96000, 1, 1000, 1);
    s->level = spin(-120, 0, 0.5, -20, 1);
    s->f1 = spin(1, 96000, 1, 20, 0);
    s->f2 = spin(1, 96000, 10, 20000, 0);
    s->chBox = hbox(4);
    for (int i = 0; i < std::max(1, app.settings.outputChannels) && i < 16; i++) {
        GtkWidget* c = check(std::to_string(i + 1), i == app.settings.measure.outChannel);
        onToggled(c, [s] { genUpdate(*s); });
        s->chans.push_back(c);
        gtk_box_pack_start(GTK_BOX(s->chBox), c, FALSE, FALSE, 0);
    }
    gridRow(g, 0, "Signal", s->type);
    gridRow(g, 1, "Frequency (Hz)", s->freq);
    gridRow(g, 2, "Level (dBFS)", s->level);
    gridRow(g, 3, "Band from (Hz)", s->f1);
    gridRow(g, 4, "Band to (Hz)", s->f2);
    gridRow(g, 5, "Output channels", s->chBox);
    gtk_box_pack_start(GTK_BOX(root), g, FALSE, FALSE, 0);
    s->info = label("", true);
    gtk_box_pack_start(GTK_BOX(root), s->info, FALSE, FALSE, 0);
    GtkWidget* warn = label("Start low: noise at high levels can damage tweeters and hearing.", true);
    gtk_label_set_line_wrap(GTK_LABEL(warn), TRUE);
    gtk_box_pack_start(GTK_BOX(root), warn, FALSE, FALSE, 0);
    s->playBtn = button("_Play", [s] { genToggle(*s); });
    gtk_style_context_add_class(gtk_widget_get_style_context(s->playBtn), "suggested-action");
    gtk_box_pack_end(GTK_BOX(root), s->playBtn, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(s->win), root);
    for (GtkWidget* w : {s->type, s->freq, s->level, s->f1, s->f2}) onChanged(w, [s] { genUpdate(*s); });
    genUpdate(*s);
    registerTool(app, "generator", s->win, [s] {
        if (s->stream) s->stream->stop();
        delete s;
    });
}

void showRta(App& app) {
    if (app.tools.count("rta")) return (void)gtk_window_present(GTK_WINDOW(app.tools["rta"]));
    auto* s = new RtaState();
    s->app = &app;
    s->win = toolWindow(GTK_WINDOW(app.window), "RTA", 1000, 620);
    GtkWidget* root = vbox(6, 8);
    GtkWidget* bar = hbox(6);
    std::vector<std::string> sizes = {"4096", "8192", "16384", "32768", "65536", "131072"};
    int si = 3;
    for (size_t i = 0; i < sizes.size(); i++)
        if (std::atoi(sizes[i].c_str()) == app.settings.rtaFftSize) si = int(i);
    s->fft = combo(sizes, si);
    s->window = combo({"Rectangular", "Hann", "Flat top", "Blackman-Harris"}, 3);
    s->avg = combo({"No averaging", "Exponential 0.5", "Exponential 0.8", "Exponential 0.95", "Forever"}, 2);
    s->display = combo({"FFT bins", "1/48 octave", "1/24 octave", "1/12 octave", "1/6 octave", "1/3 octave bands", "Octave bands"}, 3);
    s->peak = check("Peak hold", false);
    s->channel = spin(1, 64, 1, (app.settings.measure.inputs.empty() ? 0 : app.settings.measure.inputs[0]) + 1, 0);
    gtk_box_pack_start(GTK_BOX(bar), label("FFT"), FALSE, FALSE, 0);
    for (GtkWidget* w : {s->fft, s->window, s->avg, s->display, s->peak}) gtk_box_pack_start(GTK_BOX(bar), w, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), label("Input"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), s->channel, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), bar, FALSE, FALSE, 0);
    s->plot = std::make_unique<Plot>();
    s->plot->setX(Scale::Log, 15, 20000, "Hz");
    s->plot->setY(-120, 0, "dBFS");
    s->plot->setMessage("Press Start. Use the generator's pink periodic noise with a rectangular window for exact results.");
    gtk_box_pack_start(GTK_BOX(root), s->plot->widget(), TRUE, TRUE, 0);
    s->readout = label("");
    gtk_style_context_add_class(gtk_widget_get_style_context(s->readout), "eqm-mono");
    gtk_box_pack_start(GTK_BOX(root), s->readout, FALSE, FALSE, 0);
    GtkWidget* btns = hbox(6);
    s->startBtn = button("_Start", [s] {
        if (s->input.running())
            rtaStop(*s);
        else
            rtaStart(*s);
    });
    gtk_box_pack_start(GTK_BOX(btns), s->startBtn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(btns), button("_Reset averages", [s] {
                           if (s->rta) s->rta->reset();
                       }),
                       FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(btns), button("Save as _measurement", [s] { rtaSnapshot(*s); }), FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(btns), button("_Generator…", [&app] { showGenerator(app); }), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), btns, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(s->win), root);
    for (GtkWidget* w : {s->fft, s->window, s->avg}) onChanged(w, [s] {
            s->app->settings.rtaFftSize = std::atoi(comboText(s->fft).c_str());
            if (s->rta) s->rta->configure(rtaSettings(*s));
        });
    onChanged(s->display, [s] { rtaDraw(*s); });
    onToggled(s->peak, [s] { rtaDraw(*s); });
    registerTool(app, "rta", s->win, [s] {
        rtaStop(*s);
        delete s;
    });
}

}  // namespace eqmgui
