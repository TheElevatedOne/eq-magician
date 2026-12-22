// Measurement window: sweep settings, channels (multi-input capture), timing reference, level
// check and the measurement itself on a worker thread.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <thread>

#include "app.hpp"
#include "measure.hpp"
#include "signal.hpp"
#include "widgets.hpp"

using namespace eqm;

namespace eqmgui {

namespace {

const std::vector<std::pair<size_t, std::string>> kLengths = {
    {1 << 16, "64k"}, {1 << 17, "128k"}, {1 << 18, "256k"}, {1 << 19, "512k"}, {1 << 20, "1M"}, {1 << 21, "2M"}, {1 << 22, "4M"}};

struct MeasureState {
    App* app;
    GtkWidget *win, *devLabel, *fStart, *fEnd, *length, *level, *reps, *tail, *outCh, *timing, *refIn, *refOut, *name,
        *duration, *progress, *startBtn, *cancelBtn, *checkBtn, *levels, *message, *inputsBox;
    std::vector<GtkWidget*> inputChecks;
    int outChannels = 2, inChannels = 2;
    std::atomic<bool> running{false}, cancel{false};
    std::atomic<double> fraction{0};
    guint timer = 0;
};

std::string deviceName(const std::vector<audio::Device>& devs, const std::string& id, bool input) {
    for (const auto& d : devs)
        if (d.input == input && d.id == id) return d.name;
    return id.empty() ? "default" : id;
}

void readSettings(MeasureState& s, SweepMeasureSettings& m) {
    m = s.app->settings.measure;
    m.sweep.sampleRate = s.app->settings.sampleRate;
    m.sweep.fStart = spinValue(s.fStart);
    m.sweep.fEnd = spinValue(s.fEnd);
    int li = comboIndex(s.length);
    m.sweep.length = kLengths[size_t(std::max(0, li))].first;
    m.sweep.levelDbfs = spinValue(s.level);
    m.repetitions = int(spinValue(s.reps));
    m.tailS = spinValue(s.tail);
    m.outChannel = int(spinValue(s.outCh)) - 1;
    m.inputs.clear();
    for (size_t i = 0; i < s.inputChecks.size(); i++)
        if (checked(s.inputChecks[i])) m.inputs.push_back(int(i));
    m.timing = TimingRef(comboIndex(s.timing));
    m.refInChannel = int(spinValue(s.refIn)) - 1;
    m.refOutChannel = int(spinValue(s.refOut)) - 1;
    m.window = s.app->settings.window;
}

void updateDuration(MeasureState& s) {
    SweepMeasureSettings m;
    readSettings(s, m);
    double secs = double(buildStimulus(m, s.outChannels).recordFrames) / m.sweep.sampleRate;
    std::string t = "Sweep " + fmtNum(double(m.sweep.length) / m.sweep.sampleRate, 1) + " s, measurement takes about " +
                    fmtNum(secs, 1) + " s. Harmonic distortion up to H9 is kept.";
    gtk_label_set_text(GTK_LABEL(s.duration), t.c_str());
    bool loop = m.timing == TimingRef::Loopback, ac = m.timing == TimingRef::Acoustic;
    gtk_widget_set_sensitive(s.refIn, loop);
    gtk_widget_set_sensitive(s.refOut, loop || ac);
}

void refreshDevices(MeasureState& s) {
    App& app = *s.app;
    std::string err;
    auto* b = app.audio(err);
    std::vector<audio::Device> devs;
    if (b) devs = b->devices(err);
    s.outChannels = app.settings.outputChannels;
    s.inChannels = app.settings.inputChannels;
    for (const auto& d : devs) {
        if (!d.input && d.id == app.settings.outputDevice) s.outChannels = d.channels;
        if (d.input && d.id == app.settings.inputDevice) s.inChannels = d.channels;
    }
    std::string t = b ? "<b>" + b->name() + "</b> · " + std::to_string(app.settings.sampleRate) + " Hz\nOut: " +
                            deviceName(devs, app.settings.outputDevice, false) + " (" + std::to_string(s.outChannels) +
                            " ch)\nIn: " + deviceName(devs, app.settings.inputDevice, true) + " (" +
                            std::to_string(s.inChannels) + " ch)"
                      : "<b>No audio backend:</b> " + err;
    gtk_label_set_markup(GTK_LABEL(s.devLabel), t.c_str());
    gtk_spin_button_set_range(GTK_SPIN_BUTTON(s.outCh), 1, std::max(1, s.outChannels));
    gtk_spin_button_set_range(GTK_SPIN_BUTTON(s.refOut), 1, std::max(1, s.outChannels));
    gtk_spin_button_set_range(GTK_SPIN_BUTTON(s.refIn), 1, std::max(1, s.inChannels));
    // One check box per input channel.
    std::vector<bool> was;
    for (auto* c : s.inputChecks) was.push_back(checked(c));
    for (auto* c : s.inputChecks) gtk_widget_destroy(c);
    s.inputChecks.clear();
    const auto& ins = app.settings.measure.inputs;
    for (int i = 0; i < s.inChannels && i < 32; i++) {
        bool on = size_t(i) < was.size() ? was[size_t(i)] : std::find(ins.begin(), ins.end(), i) != ins.end();
        GtkWidget* c = check(std::to_string(i + 1), on);
        onToggled(c, [&s] { updateDuration(s); });
        s.inputChecks.push_back(c);
        gtk_box_pack_start(GTK_BOX(s.inputsBox), c, FALSE, FALSE, 0);
    }
    gtk_widget_show_all(s.inputsBox);
}

void setRunning(MeasureState& s, bool on) {
    s.running = on;
    gtk_widget_set_sensitive(s.startBtn, !on);
    gtk_widget_set_sensitive(s.checkBtn, !on);
    gtk_widget_set_sensitive(s.cancelBtn, on);
}

void startMeasurement(MeasureState& s) {
    App& app = *s.app;
    std::string err;
    auto* b = app.audio(err);
    if (!b) return errorDialog(GTK_WINDOW(s.win), "No audio backend: " + err);
    audio::MeasureRequest r;
    r.outDevice = app.settings.outputDevice;
    r.inDevice = app.settings.inputDevice;
    r.outChannels = s.outChannels;
    r.inChannels = s.inChannels;
    readSettings(s, r.settings);
    if (r.settings.inputs.empty()) return errorDialog(GTK_WINDOW(s.win), "Select at least one input channel.");
    // Calibration files and the SPL calibration of the input.
    if (!app.settings.micCalPath.empty() && !r.settings.micCal.load(app.settings.micCalPath, err))
        return errorDialog(GTK_WINDOW(s.win), "Microphone calibration: " + err);
    if (!app.settings.cardCalPath.empty() && !r.settings.cardCal.load(app.settings.cardCalPath, err))
        return errorDialog(GTK_WINDOW(s.win), "Sound card calibration: " + err);
    r.settings.inputCalDb = app.settings.splCalDb;
    app.settings.measure = r.settings;
    app.settings.measure.micCal = {};
    app.settings.measure.cardCal = {};
    saveSettings(app.settings);

    std::string base = entryText(s.name);
    setRunning(s, true);
    s.cancel = false;
    s.fraction = 0;
    gtk_label_set_text(GTK_LABEL(s.message), "Measuring…");
    s.timer = g_timeout_add(100, [](gpointer d) -> gboolean {
        auto* st = static_cast<MeasureState*>(d);
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(st->progress), st->fraction.load());
        return st->running ? G_SOURCE_CONTINUE : (st->timer = 0, G_SOURCE_REMOVE);
    }, &s);
    struct Done {
        MeasureState* s;
        bool ok;
        std::string err, base;
        ProcessResult res;
    };
    std::thread([&s, b, r, base] {
        auto* d = new Done{&s, false, {}, base, {}};
        d->ok = audio::runSweepMeasurement(*b, r, d->res,
                                           [&s](double p) {
                                               s.fraction = p;
                                               return !s.cancel.load();
                                           },
                                           d->err);
        g_idle_add([](gpointer p) -> gboolean {
            auto* d = static_cast<Done*>(p);
            MeasureState& s = *d->s;
            App& app = *s.app;
            setRunning(s, false);
            gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(s.progress), d->ok ? 1.0 : 0.0);
            if (!d->ok) {
                gtk_label_set_text(GTK_LABEL(s.message), ("Failed: " + d->err).c_str());
            } else {
                std::string msg = "Done.";
                for (size_t i = 0; i < d->res.measurements.size(); i++) {
                    Measurement m = d->res.measurements[i];
                    std::string nm = d->base.empty() ? app.nextName() : d->base;
                    if (d->res.measurements.size() > 1) nm += " in" + std::to_string(m.inputChannel + 1);
                    m.name = nm;
                    msg += " " + nm + ": input peak " + fmtNum(d->res.peakDbfs[size_t(m.inputChannel)], 1) + " dBFS.";
                    app.add(std::move(m));
                }
                if (!d->res.warning.empty()) msg += "\nWarning: " + d->res.warning;
                gtk_label_set_text(GTK_LABEL(s.message), msg.c_str());
                app.setStatus(msg);
            }
            delete d;
            return G_SOURCE_REMOVE;
        }, d);
    }).detach();
}

// Plays periodic pink noise at the sweep level for 1.5 s and reports the input levels.
void checkLevels(MeasureState& s) {
    App& app = *s.app;
    std::string err;
    auto* b = app.audio(err);
    if (!b) return errorDialog(GTK_WINDOW(s.win), "No audio backend: " + err);
    SweepMeasureSettings m;
    readSettings(s, m);
    setRunning(s, true);
    gtk_label_set_text(GTK_LABEL(s.levels), "Checking levels…");
    struct Done {
        MeasureState* s;
        std::string text;
    };
    std::thread([&s, b, m, outDev = app.settings.outputDevice, inDev = app.settings.inputDevice] {
        const double fs = m.sweep.sampleRate;
        Generator gen(fs);
        GeneratorSettings g;
        g.type = GenType::PeriodicPink;
        g.levelDbfs = m.sweep.levelDbfs - 3;  // pink noise RMS a little under the sweep's peak level
        g.fStart = m.sweep.fStart;
        g.fEnd = m.sweep.fEnd;
        g.channelMask = 1u << m.outChannel;
        gen.configure(g);
        std::vector<double> peak(size_t(s.inChannels), 0), sum(size_t(s.inChannels), 0);
        size_t n = 0;
        std::mutex mu;
        std::string err, text;
        auto cap = b->openCapture(inDev, int(fs), s.inChannels,
                                  [&](const float* d, size_t frames, int ch) {
                                      std::lock_guard<std::mutex> l(mu);
                                      for (size_t i = 0; i < frames; i++)
                                          for (int c = 0; c < ch && c < s.inChannels; c++) {
                                              double v = d[i * size_t(ch) + size_t(c)];
                                              peak[size_t(c)] = std::max(peak[size_t(c)], std::fabs(v));
                                              sum[size_t(c)] += v * v;
                                          }
                                      n += frames;
                                  },
                                  err);
        std::unique_ptr<audio::Stream> play;
        if (cap) play = b->openPlayback(outDev, int(fs), s.outChannels, [&](float* d, size_t f, int c) { gen.render(d, f, c); }, err);
        if (cap && play) {
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            {
                std::lock_guard<std::mutex> l(mu);
                std::fill(peak.begin(), peak.end(), 0.0);
                std::fill(sum.begin(), sum.end(), 0.0);
                n = 0;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1500));
            play->stop();
            cap->stop();
            std::lock_guard<std::mutex> l(mu);
            for (int c = 0; c < s.inChannels; c++) {
                double pk = linToDb(peak[size_t(c)], -120), rms = n ? 10 * std::log10(sum[size_t(c)] / double(n) + 1e-30) : -120;
                text += "In " + std::to_string(c + 1) + ": peak " + fmtNum(pk, 1) + " dBFS, RMS " + fmtNum(rms, 1) + " dBFS";
                if (pk > -1) text += "  ⚠ too hot, lower the level";
                else if (pk < -50) text += "  (very low)";
                text += "\n";
            }
        } else {
            text = "Level check failed: " + err;
        }
        g_idle_add([](gpointer p) -> gboolean {
            auto* d = static_cast<Done*>(p);
            setRunning(*d->s, false);
            gtk_label_set_text(GTK_LABEL(d->s->levels), d->text.c_str());
            delete d;
            return G_SOURCE_REMOVE;
        }, new Done{&s, text});
    }).detach();
}

}  // namespace

void showMeasureDialog(App& app) {
    if (app.tools.count("measure")) {
        gtk_window_present(GTK_WINDOW(app.tools["measure"]));
        return;
    }
    auto* s = new MeasureState();
    s->app = &app;
    const auto& m = app.settings.measure;
    s->win = toolWindow(GTK_WINDOW(app.window), "Measure", 560, 640);
    GtkWidget* root = vbox(8, 10);

    GtkWidget* devRow = hbox(8);
    s->devLabel = label("");
    gtk_box_pack_start(GTK_BOX(devRow), s->devLabel, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(devRow), button("_Devices…", [&app] { showPreferences(app); }), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), frame("Audio", devRow), FALSE, FALSE, 0);

    GtkWidget* g = grid();
    s->fStart = spin(1, 1000, 1, m.sweep.fStart, 1);
    s->fEnd = spin(1000, 96000, 100, m.sweep.fEnd, 0);
    std::vector<std::string> lens;
    int li = 2;
    for (size_t i = 0; i < kLengths.size(); i++) {
        lens.push_back(kLengths[i].second);
        if (kLengths[i].first == m.sweep.length) li = int(i);
    }
    s->length = combo(lens, li);
    s->level = spin(-60, 0, 0.5, m.sweep.levelDbfs, 1);
    s->reps = spin(1, 16, 1, m.repetitions, 0);
    s->tail = spin(0.2, 10, 0.1, m.tailS, 1);
    gridRow(g, 0, "Start frequency (Hz)", s->fStart);
    gridRow(g, 1, "End frequency (Hz)", s->fEnd);
    gridRow(g, 2, "Length (samples)", s->length);
    gridRow(g, 3, "Level (dBFS peak)", s->level);
    gridRow(g, 4, "Repetitions (averaged)", s->reps);
    gridRow(g, 5, "IR length / tail (s)", s->tail);
    gtk_box_pack_start(GTK_BOX(root), frame("Sweep", g), FALSE, FALSE, 0);

    GtkWidget* g2 = grid();
    s->outCh = spin(1, 64, 1, m.outChannel + 1, 0);
    s->inputsBox = hbox(4);
    s->timing = combo({"None (t = 0 at the IR peak)", "Loopback (electrical reference)", "Acoustic (reference speaker)"},
                      int(m.timing));
    s->refIn = spin(1, 64, 1, m.refInChannel + 1, 0);
    s->refOut = spin(1, 64, 1, m.refOutChannel + 1, 0);
    gridRow(g2, 0, "Output channel", s->outCh);
    gridRow(g2, 1, "Input channels", s->inputsBox);
    gridRow(g2, 2, "Timing reference", s->timing);
    gridRow(g2, 3, "Reference input channel", s->refIn);
    gridRow(g2, 4, "Reference output channel", s->refOut);
    GtkWidget* hint = label("Several input channels are measured at once (one measurement each).\n"
                            "Loopback: wire the reference output to the reference input.",
                            true);
    gtk_grid_attach(GTK_GRID(g2), hint, 0, 5, 3, 1);
    gtk_box_pack_start(GTK_BOX(root), frame("Channels", g2), FALSE, FALSE, 0);

    GtkWidget* g3 = grid();
    s->name = entry("");
    gtk_entry_set_placeholder_text(GTK_ENTRY(s->name), app.nextName().c_str());
    gridRow(g3, 0, "Name", s->name);
    gtk_box_pack_start(GTK_BOX(root), g3, FALSE, FALSE, 0);

    s->duration = label("", true);
    gtk_label_set_line_wrap(GTK_LABEL(s->duration), TRUE);
    gtk_box_pack_start(GTK_BOX(root), s->duration, FALSE, FALSE, 0);
    s->levels = label("");
    gtk_style_context_add_class(gtk_widget_get_style_context(s->levels), "eqm-mono");
    gtk_box_pack_start(GTK_BOX(root), s->levels, FALSE, FALSE, 0);
    s->progress = gtk_progress_bar_new();
    gtk_box_pack_start(GTK_BOX(root), s->progress, FALSE, FALSE, 0);
    s->message = label("");
    gtk_label_set_line_wrap(GTK_LABEL(s->message), TRUE);
    gtk_box_pack_start(GTK_BOX(root), s->message, FALSE, FALSE, 0);

    GtkWidget* btns = hbox(6);
    s->checkBtn = button("Check _levels", [s] { checkLevels(*s); });
    s->cancelBtn = button("_Cancel", [s] { s->cancel = true; });
    s->startBtn = button("_Start measuring", [s] { startMeasurement(*s); });
    gtk_style_context_add_class(gtk_widget_get_style_context(s->startBtn), "suggested-action");
    gtk_widget_set_sensitive(s->cancelBtn, FALSE);
    gtk_box_pack_start(GTK_BOX(btns), s->checkBtn, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(btns), s->startBtn, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(btns), s->cancelBtn, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(root), btns, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(s->win), root);

    for (GtkWidget* w : {s->fStart, s->fEnd, s->length, s->level, s->reps, s->tail, s->outCh, s->timing, s->refIn, s->refOut})
        onChanged(w, [s] { updateDuration(*s); });
    refreshDevices(*s);
    updateDuration(*s);
    // Devices may have been changed in the preferences meanwhile.
    g_signal_connect(s->win, "focus-in-event", G_CALLBACK(+[](GtkWidget*, GdkEvent*, gpointer d) -> gboolean {
                         auto* st = static_cast<MeasureState*>(d);
                         if (!st->running) refreshDevices(*st);
                         return FALSE;
                     }),
                     s);
    g_signal_connect(s->win, "delete-event", G_CALLBACK(+[](GtkWidget*, GdkEvent*, gpointer d) -> gboolean {
                         return static_cast<MeasureState*>(d)->running.load() ? TRUE : FALSE;
                     }),
                     s);
    registerTool(app, "measure", s->win, [s] {
        if (s->timer) g_source_remove(s->timer);
        delete s;
    });
}

}  // namespace eqmgui
