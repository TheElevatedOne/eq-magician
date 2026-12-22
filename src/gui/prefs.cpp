// Preferences: audio backend and devices, calibration files, SPL calibration, analysis defaults.
#include <cmath>

#include "app.hpp"
#include "textutil.hpp"
#include "widgets.hpp"

using namespace eqm;

namespace eqmgui {

namespace {

struct PrefsState {
    App* app;
    GtkWidget *win, *backend, *out, *in, *rate, *devInfo, *micLabel, *cardLabel, *splOn, *splDb, *smoothing, *lShape, *lMs,
        *rShape, *rMs, *fdw, *fdwCycles;
    bool loading = false;
};

const std::vector<std::pair<std::string, std::string>> kShapes = {{"rect", "Rectangular"},
                                                                  {"hann", "Hann"},
                                                                  {"tukey0.25", "Tukey 0.25"},
                                                                  {"tukey0.5", "Tukey 0.5"},
                                                                  {"blackman-harris", "Blackman-Harris"}};

void fillDevices(PrefsState& s) {
    App& app = *s.app;
    s.loading = true;
    std::string err;
    auto* b = app.audio(err);
    std::vector<audio::Device> devs;
    if (b) devs = b->devices(err);
    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(s.out));
    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(s.in));
    for (const auto& d : devs) {
        std::string lbl = d.name + " (" + std::to_string(d.channels) + " ch)" + (d.isDefault ? " – default" : "");
        GtkWidget* c = d.input ? s.in : s.out;
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(c), d.id.c_str(), lbl.c_str());
    }
    if (!gtk_combo_box_set_active_id(GTK_COMBO_BOX(s.out), app.settings.outputDevice.c_str()))
        gtk_combo_box_set_active(GTK_COMBO_BOX(s.out), 0);
    if (!gtk_combo_box_set_active_id(GTK_COMBO_BOX(s.in), app.settings.inputDevice.c_str()))
        gtk_combo_box_set_active(GTK_COMBO_BOX(s.in), 0);
    std::string info = b ? "Using " + b->name() + ". " : "No audio backend: " + err + ". ";
    if (b && b->name() == "sim")
        info += "Simulated devices: output 1 = speaker in a simulated room, output 2 = loopback, output 3 = second speaker.";
    else if (b && b->name() == "pipewire")
        info += "Inputs named \"Monitor of …\" record what an output plays.";
    gtk_label_set_text(GTK_LABEL(s.devInfo), info.c_str());
    s.loading = false;
}

void store(PrefsState& s) {
    if (s.loading) return;
    App& app = *s.app;
    auto& st = app.settings;
    std::string backend = comboId(s.backend);
    bool backendChanged = backend != st.backend;
    st.backend = backend;
    if (backendChanged) {
        app.resetAudio();
        st.outputDevice.clear();
        st.inputDevice.clear();
        fillDevices(s);
    }
    st.outputDevice = comboId(s.out);
    st.inputDevice = comboId(s.in);
    st.sampleRate = std::atoi(comboText(s.rate).c_str());
    st.measure.sweep.sampleRate = st.sampleRate;
    // Remember the channel counts of the chosen devices.
    std::string err;
    if (auto* b = app.audio(err))
        for (const auto& d : b->devices(err)) {
            if (!d.input && d.id == st.outputDevice) st.outputChannels = d.channels;
            if (d.input && d.id == st.inputDevice) st.inputChannels = d.channels;
        }
    st.splCalDb = checked(s.splOn) ? spinValue(s.splDb) : std::nan("");
    gtk_widget_set_sensitive(s.splDb, checked(s.splOn));
    parseSmoothing(comboId(s.smoothing), st.smoothing);
    windowShapeFromName(comboId(s.lShape), st.window.leftShape);
    windowShapeFromName(comboId(s.rShape), st.window.rightShape);
    st.window.leftMs = spinValue(s.lMs);
    st.window.rightMs = spinValue(s.rMs);
    st.window.freqDependent = checked(s.fdw);
    st.window.fdwCycles = spinValue(s.fdwCycles);
    st.measure.window = st.window;
    saveSettings(st);
    app.updateStatusRight();
}

GtkWidget* calRow(PrefsState& s, bool mic) {
    GtkWidget* row = hbox(6);
    GtkWidget* l = label("");
    gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_START);
    (mic ? s.micLabel : s.cardLabel) = l;
    auto refresh = [&s, mic, l] {
        const std::string& p = mic ? s.app->settings.micCalPath : s.app->settings.cardCalPath;
        gtk_label_set_text(GTK_LABEL(l), p.empty() ? "none" : p.c_str());
    };
    refresh();
    gtk_box_pack_start(GTK_BOX(row), l, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(row), button("Choose…", [&s, mic, refresh] {
                           App& app = *s.app;
                           std::string p = chooseFile(GTK_WINDOW(s.win), false, mic ? "Microphone calibration" : "Sound card calibration",
                                                      {{"Calibration files", {"*.txt", "*.cal", "*.frd"}}}, "", app.settings.lastDir);
                           if (p.empty()) return;
                           Calibration c;
                           std::string err;
                           if (!c.load(p, err)) return errorDialog(GTK_WINDOW(s.win), err);
                           (mic ? app.settings.micCalPath : app.settings.cardCalPath) = p;
                           saveSettings(app.settings);
                           refresh();
                           app.updateStatusRight();
                           if (mic && c.sensFactorDb != 0)
                               infoDialog(GTK_WINDOW(s.win), "The file has a sensitivity factor of " + fmtNum(c.sensFactorDb, 2) +
                                                                 " dB. Calibrate the SPL with the SPL meter to use absolute levels.");
                       }),
                       FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(row), button("Clear", [&s, mic, refresh] {
                           (mic ? s.app->settings.micCalPath : s.app->settings.cardCalPath).clear();
                           saveSettings(s.app->settings);
                           refresh();
                           s.app->updateStatusRight();
                       }),
                       FALSE, FALSE, 0);
    return row;
}

}  // namespace

void showPreferences(App& app) {
    if (app.tools.count("prefs")) {
        gtk_window_present(GTK_WINDOW(app.tools["prefs"]));
        return;
    }
    auto* s = new PrefsState();
    s->app = &app;
    s->loading = true;
    const auto& st = app.settings;
    s->win = toolWindow(GTK_WINDOW(app.window), "Preferences", 620, 640);
    GtkWidget* root = vbox(8, 10);

    GtkWidget* g = grid();
    std::vector<std::pair<std::string, std::string>> backends = {{"auto", "Automatic (PipeWire, then PulseAudio)"}};
    for (const auto& n : audio::backendNames()) {
        std::string lbl = n == "pipewire" ? "PipeWire (native)" : n == "pulse" ? "PulseAudio" : n == "portaudio" ? "PortAudio" : "Simulated room (no hardware)";
        backends.push_back({n, lbl});
    }
    s->backend = comboIds(backends, st.backend);
    s->out = gtk_combo_box_text_new();
    s->in = gtk_combo_box_text_new();
    std::vector<std::string> rates = {"44100", "48000", "88200", "96000", "176400", "192000"};
    int ri = 1;
    for (size_t i = 0; i < rates.size(); i++)
        if (std::atoi(rates[i].c_str()) == st.sampleRate) ri = int(i);
    s->rate = combo(rates, ri);
    gridRow(g, 0, "Audio system", s->backend);
    gridRow(g, 1, "Output device", s->out);
    gridRow(g, 2, "Input device", s->in);
    gridRow(g, 3, "Sample rate (Hz)", s->rate);
    s->devInfo = label("", true);
    gtk_label_set_line_wrap(GTK_LABEL(s->devInfo), TRUE);
    gtk_grid_attach(GTK_GRID(g), s->devInfo, 0, 4, 3, 1);
    gtk_grid_attach(GTK_GRID(g), button("_Refresh devices", [s] {
                        s->app->resetAudio();
                        fillDevices(*s);
                    }),
                    0, 5, 1, 1);
    gtk_box_pack_start(GTK_BOX(root), frame("Audio", g), FALSE, FALSE, 0);

    GtkWidget* g2 = grid();
    gridRow(g2, 0, "Microphone", calRow(*s, true));
    gridRow(g2, 1, "Sound card", calRow(*s, false));
    s->splOn = check("Input is SPL calibrated, offset (dB)", !std::isnan(st.splCalDb));
    s->splDb = spin(0, 200, 0.1, std::isnan(st.splCalDb) ? 120 : st.splCalDb, 2);
    gtk_widget_set_sensitive(s->splDb, !std::isnan(st.splCalDb));
    GtkWidget* splRow = hbox(6);
    gtk_box_pack_start(GTK_BOX(splRow), s->splOn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(splRow), s->splDb, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(splRow), button("SPL meter…", [&app] { showSplMeter(app); }), FALSE, FALSE, 0);
    gridRow(g2, 2, "Level", splRow);
    GtkWidget* calHint = label("The offset converts dBFS into dB SPL. Use the SPL meter's Calibrate button with a "
                               "calibrator or a reference meter.",
                               true);
    gtk_label_set_line_wrap(GTK_LABEL(calHint), TRUE);
    gtk_grid_attach(GTK_GRID(g2), calHint, 0, 3, 3, 1);
    gtk_box_pack_start(GTK_BOX(root), frame("Calibration", g2), FALSE, FALSE, 0);

    GtkWidget* g3 = grid();
    std::vector<std::pair<std::string, std::string>> sms;
    for (const auto& c : smoothingChoices()) sms.push_back({c, c});
    s->smoothing = comboIds(sms, smoothingName(st.smoothing));
    s->lShape = comboIds(kShapes, windowShapeName(st.window.leftShape));
    s->lMs = spin(0, 5000, 1, st.window.leftMs, 1);
    s->rShape = comboIds(kShapes, windowShapeName(st.window.rightShape));
    s->rMs = spin(1, 10000, 10, st.window.rightMs, 1);
    s->fdw = check("Frequency dependent window, cycles", st.window.freqDependent);
    s->fdwCycles = spin(1, 100, 1, st.window.fdwCycles, 0);
    gridRow(g3, 0, "Export smoothing", s->smoothing);
    gridRow(g3, 1, "Left window", s->lShape, s->lMs);
    gridRow(g3, 2, "Right window", s->rShape, s->rMs);
    GtkWidget* fdwRow = hbox(6);
    gtk_box_pack_start(GTK_BOX(fdwRow), s->fdw, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(fdwRow), s->fdwCycles, FALSE, FALSE, 0);
    gridRow(g3, 3, "", fdwRow);
    gtk_grid_attach(GTK_GRID(g3), label("Window defaults apply to new measurements (ms).", true), 0, 4, 3, 1);
    gtk_box_pack_start(GTK_BOX(root), frame("Analysis", g3), FALSE, FALSE, 0);

    gtk_container_add(GTK_CONTAINER(s->win), root);
    fillDevices(*s);
    s->loading = false;
    for (GtkWidget* w : {s->backend, s->out, s->in, s->rate, s->splDb, s->smoothing, s->lShape, s->lMs, s->rShape, s->rMs,
                         s->fdwCycles})
        onChanged(w, [s] { store(*s); });
    onToggled(s->splOn, [s] { store(*s); });
    onToggled(s->fdw, [s] { store(*s); });
    registerTool(app, "prefs", s->win, [s] { delete s; });
}

}  // namespace eqmgui
