// eq-magician: GTK 3 GUI. Main window with the measurement list, graph views, menus and tool bar.
#include <gtk/gtk.h>

#include <algorithm>
#include <cmath>
#include <cstring>

#include "analysis.hpp"
#include "app.hpp"
#include "arith.hpp"
#include "io.hpp"
#include "measure.hpp"
#include "roomsim.hpp"
#include "textutil.hpp"
#include "widgets.hpp"

using namespace eqm;

namespace eqmgui {

bool gOffscreen = false;  // screenshot mode: every window is a GtkOffscreenWindow

eqm::audio::Backend* App::audio(std::string& err) {
    if (backend && backendName == settings.backend) return backend.get();
    backend.reset();
    backend = eqm::audio::createBackend(settings.backend, err);
    backendName = settings.backend;
    updateStatusRight();
    return backend.get();
}

void App::resetAudio() {
    backend.reset();
    backendName.clear();
}

std::string App::nextName() const {
    int maxId = 0;
    for (const auto& m : ms) maxId = std::max(maxId, m->id);
    return "Meas " + std::to_string(maxId + 1);
}

void App::add(Measurement m, bool sel) {
    int maxId = 0;
    for (const auto& x : ms) maxId = std::max(maxId, x->id);
    m.id = maxId + 1;
    if (m.name.empty()) m.name = "Meas " + std::to_string(m.id);
    m.color = defaultTraceColor(int(ms.size()));
    ms.push_back(std::make_shared<const Measurement>(std::move(m)));
    if (sel) selected = int(ms.size()) - 1;
    dirty = true;
    changed(true);
}

void App::modify(int index, const std::function<void(Measurement&)>& fn) {
    if (index < 0 || index >= int(ms.size())) return;
    auto copy = std::make_shared<Measurement>(*ms[size_t(index)]);
    fn(*copy);
    ms[size_t(index)] = copy;
    dirty = true;
}

void App::remove(int index) {
    if (index < 0 || index >= int(ms.size())) return;
    ms.erase(ms.begin() + index);
    if (selected >= int(ms.size())) selected = int(ms.size()) - 1;
    dirty = true;
    changed(true);
}

void App::select(int index) {
    if (index == selected) return;
    selected = index;
    changed(false);
}

int App::listen(std::function<void()> fn) {
    int id = nextListener++;
    listeners[id] = std::move(fn);
    return id;
}

void App::unlisten(int id) { listeners.erase(id); }

void App::setStatus(const std::string& s) {
    if (status) gtk_label_set_text(GTK_LABEL(status), s.c_str());
}

void App::updateStatusRight() {
    if (!statusRight) return;
    std::string cal = std::isnan(settings.splCalDb) ? "input not SPL calibrated" : "SPL cal " + fmtNum(settings.splCalDb, 1) + " dB";
    std::string be = backend ? backend->name() : settings.backend;
    std::string s = be + " · " + std::to_string(settings.sampleRate) + " Hz · " + cal;
    if (!settings.micCalPath.empty()) s += " · mic cal " + baseName(settings.micCalPath);
    gtk_label_set_text(GTK_LABEL(statusRight), s.c_str());
}

namespace {

std::string colorHex(uint32_t c) {
    char b[16];
    std::snprintf(b, sizeof b, "#%06x", c & 0xffffff);
    return b;
}

void updateTitle(App& app) {
    std::string t = "EQ Magician";
    if (!app.sessionPath.empty()) t += " – " + baseName(app.sessionPath);
    if (app.dirty) t += " *";
    gtk_window_set_title(GTK_WINDOW(app.window), t.c_str());
}

bool gListUpdating = false;

}  // namespace

void App::refreshList() {
    if (!list) return;
    gListUpdating = true;
    GList* children = gtk_container_get_children(GTK_CONTAINER(list));
    for (GList* c = children; c; c = c->next) gtk_widget_destroy(GTK_WIDGET(c->data));
    g_list_free(children);
    for (size_t i = 0; i < ms.size(); i++) {
        const auto& m = ms[i];
        GtkWidget* row = hbox(6);
        gtk_container_set_border_width(GTK_CONTAINER(row), 3);
        GtkWidget* vis = gtk_check_button_new();
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(vis), m->visible);
        gtk_widget_set_tooltip_text(vis, "Show in overlays");
        int idx = int(i);
        onToggled(vis, [this, vis, idx] {
            if (gListUpdating) return;
            modify(idx, [&](Measurement& x) { x.visible = checked(vis); });
            changed(false);
        });
        GdkRGBA rgba;
        gdk_rgba_parse(&rgba, colorHex(m->color).c_str());
        GtkWidget* col = gtk_color_button_new_with_rgba(&rgba);
        gtk_style_context_add_class(gtk_widget_get_style_context(col), "eqm-swatch");
        connect(col, "color-set", [this, col, idx] {
            GdkRGBA c;
            gtk_color_chooser_get_rgba(GTK_COLOR_CHOOSER(col), &c);
            uint32_t v = uint32_t(c.red * 255) << 16 | uint32_t(c.green * 255) << 8 | uint32_t(c.blue * 255);
            modify(idx, [&](Measurement& x) { x.color = v; });
            changed(false);
        });
        GtkWidget* name = gtk_label_new(nullptr);
        std::string sub = m->hasIr() ? (m->hasSweep ? "sweep" : "IR") : "FR";
        if (!m->eq.empty()) sub += " · EQ " + std::to_string(m->eq.size());
        gchar* esc = g_markup_escape_text(m->name.c_str(), -1);
        std::string markup = "<b>" + std::to_string(i + 1) + "</b>  " + esc + "\n<small>" + sub + " · " + m->date + "</small>";
        g_free(esc);
        gtk_label_set_markup(GTK_LABEL(name), markup.c_str());
        gtk_label_set_xalign(GTK_LABEL(name), 0);
        gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
        gtk_widget_set_tooltip_text(name, m->notes.empty() ? m->name.c_str() : (m->name + "\n\n" + m->notes).c_str());
        gtk_box_pack_start(GTK_BOX(row), vis, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(row), col, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(row), name, TRUE, TRUE, 0);
        gtk_list_box_insert(GTK_LIST_BOX(list), row, -1);
    }
    gtk_widget_show_all(list);
    if (selected >= 0) {
        GtkListBoxRow* r = gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), selected);
        if (r) gtk_list_box_select_row(GTK_LIST_BOX(list), r);
    }
    gListUpdating = false;
}

void App::refreshViews() {
    if (!notebook) return;
    int page = gtk_notebook_get_current_page(GTK_NOTEBOOK(notebook));
    if (page >= 0 && page < int(views.size()) && views[size_t(page)].update) views[size_t(page)].update();
}

void App::changed(bool listChanged) {
    if (listChanged) refreshList();
    else if (list && selected >= 0) {
        gListUpdating = true;
        GtkListBoxRow* r = gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), selected);
        if (r) gtk_list_box_select_row(GTK_LIST_BOX(list), r);
        gListUpdating = false;
    }
    refreshViews();
    auto copy = listeners;
    for (auto& [id, fn] : copy) fn();
    if (window) updateTitle(*this);
}

bool App::openFile(const std::string& path) {
    std::string err;
    std::string ext = toLower(path.substr(path.find_last_of('.') == std::string::npos ? path.size() : path.find_last_of('.')));
    if (ext == ".eqm") {
        std::vector<Measurement> loaded;
        if (!loadSession(path, loaded, err)) {
            errorDialog(GTK_WINDOW(window), err);
            return false;
        }
        ms.clear();
        for (auto& m : loaded) ms.push_back(std::make_shared<const Measurement>(std::move(m)));
        selected = ms.empty() ? -1 : 0;
        sessionPath = path;
        dirty = false;
        changed(true);
        setStatus("Opened " + path);
        return true;
    }
    if (ext == ".wav" || ext == ".flac" || ext == ".aif" || ext == ".aiff") {
        std::vector<Measurement> v;
        if (!importImpulseWav(path, v, err)) {
            errorDialog(GTK_WINDOW(window), err);
            return false;
        }
        for (auto& m : v) add(std::move(m));
        setStatus("Imported " + path);
        return true;
    }
    Measurement m;
    if (!importFrequencyResponse(path, m, err)) {
        errorDialog(GTK_WINDOW(window), err);
        return false;
    }
    add(std::move(m));
    setStatus("Imported " + path);
    return true;
}

bool App::saveSession(const std::string& path) {
    std::vector<Measurement> v;
    for (const auto& m : ms) v.push_back(*m);
    std::string err;
    if (!eqm::saveSession(path, v, err)) {
        errorDialog(GTK_WINDOW(window), err);
        return false;
    }
    sessionPath = path;
    dirty = false;
    updateTitle(*this);
    setStatus("Saved " + path);
    return true;
}

bool registerTool(App& app, const std::string& name, GtkWidget* win, std::function<void()> onClose) {
    auto it = app.tools.find(name);
    if (it != app.tools.end()) {
        gtk_widget_destroy(win);
        gtk_window_present(GTK_WINDOW(it->second));
        return false;
    }
    app.tools[name] = win;
    auto* cb = new std::function<void()>([&app, name, onClose] {
        app.tools.erase(name);
        if (onClose) onClose();
    });
    g_signal_connect_data(
        win, "destroy", G_CALLBACK(+[](GtkWidget*, gpointer d) { (*static_cast<std::function<void()>*>(d))(); }), cb,
        [](gpointer d, GClosure*) { delete static_cast<std::function<void()>*>(d); }, GConnectFlags(0));
    gtk_widget_show_all(win);
    return true;
}

namespace {

const std::vector<FileFilter> kSessionFilter = {{"EQ Magician sessions", {"*.eqm"}}};
const std::vector<FileFilter> kImportFilter = {
    {"Measurements (sessions, text, WAV)", {"*.eqm", "*.txt", "*.frd", "*.csv", "*.wav", "*.flac"}},
    {"Frequency response text", {"*.txt", "*.frd", "*.csv"}},
    {"Impulse response audio", {"*.wav", "*.flac", "*.aif", "*.aiff"}}};

bool confirmDiscard(App& app) {
    if (!app.dirty || app.ms.empty()) return true;
    return confirm(GTK_WINDOW(app.window), "Discard the unsaved measurements?");
}

void doOpen(App& app) {
    auto files = chooseFiles(GTK_WINDOW(app.window), "Open or import", kImportFilter, app.settings.lastDir);
    for (const auto& f : files) {
        if (toLower(f).size() > 4 && toLower(f).substr(f.size() - 4) == ".eqm" && !confirmDiscard(app)) continue;
        app.openFile(f);
    }
}

void doSave(App& app, bool as) {
    std::string path = app.sessionPath;
    if (as || path.empty()) {
        path = chooseFile(GTK_WINDOW(app.window), true, "Save session", kSessionFilter, "measurements.eqm", app.settings.lastDir);
        if (path.empty()) return;
        if (path.find('.') == std::string::npos) path += ".eqm";
    }
    app.saveSession(path);
}

void doExportFr(App& app) {
    auto m = app.current();
    if (!m) return;
    std::string path = chooseFile(GTK_WINDOW(app.window), true, "Export frequency response", {{"Text", {"*.txt"}}},
                                  m->name + ".txt", app.settings.lastDir);
    if (path.empty()) return;
    FrOptions o;
    o.smoothing = app.settings.smoothing;
    o.ppo = 96;
    std::string err;
    if (!exportFrequencyResponse(path, *m, o, err)) errorDialog(GTK_WINDOW(app.window), err);
    else app.setStatus("Exported " + path + " (" + smoothingName(o.smoothing) + " smoothing)");
}

void doExportIr(App& app) {
    auto m = app.current();
    if (!m) return;
    std::string path = chooseFile(GTK_WINDOW(app.window), true, "Export impulse response", {{"WAV", {"*.wav"}}},
                                  m->name + ".wav", app.settings.lastDir);
    if (path.empty()) return;
    std::string err;
    if (!exportImpulseWav(path, *m, false, false, err)) errorDialog(GTK_WINDOW(app.window), err);
    else app.setStatus("Exported " + path);
}

void doExportPng(App& app) {
    int page = gtk_notebook_get_current_page(GTK_NOTEBOOK(app.notebook));
    if (page < 0 || page >= int(app.views.size())) return;
    std::string path = chooseFile(GTK_WINDOW(app.window), true, "Export graph", {{"PNG image", {"*.png"}}},
                                  app.views[size_t(page)].name + ".png", app.settings.lastDir);
    if (path.empty()) return;
    if (!app.views[size_t(page)].png(path)) errorDialog(GTK_WINDOW(app.window), "cannot write " + path);
}

void doRename(App& app) {
    auto m = app.current();
    if (!m) return;
    std::string name = m->name;
    if (!askText(GTK_WINDOW(app.window), "Rename", "Name of the measurement:", name)) return;
    app.modify(app.selected, [&](Measurement& x) { x.name = name; });
    app.changed(true);
}

void doNotes(App& app) {
    auto m = app.current();
    if (!m) return;
    std::string notes = m->notes;
    if (!askText(GTK_WINDOW(app.window), "Notes", "Notes for " + m->name + ":", notes, true)) return;
    app.modify(app.selected, [&](Measurement& x) { x.notes = notes; });
    app.changed(true);
}

void doInfo(App& app) {
    auto m = app.current();
    if (!m) return;
    std::string s = m->name + "\n\nDate: " + m->date + "\nSample rate: " + fmtNum(m->sampleRate, 0) + " Hz\n";
    if (m->hasIr()) {
        s += "Impulse response: " + fmtNum(m->durationS(), 2) + " s, t0 at sample " + std::to_string(m->t0) + "\n";
        s += "IR peak at " + fmtNum(m->peakMs(), 3) + " ms\n";
    } else {
        s += "Frequency response: " + std::to_string(m->frFreq.size()) + " points\n";
    }
    if (m->hasSweep)
        s += "Sweep: " + fmtNum(m->sweep.fStart, 0) + "–" + fmtNum(m->sweep.fEnd, 0) + " Hz, " + std::to_string(m->sweep.length) +
             " samples, " + fmtNum(m->sweep.levelDbfs, 1) + " dBFS\n";
    s += std::string("Level: ") + (m->splCalibrated ? "dB SPL" : "dBFS") + " (offset " + fmtNum(m->levelOffsetDb, 2) + " dB)\n";
    if (!m->backend.empty())
        s += "Audio: " + m->backend + ", out " + (m->outputDevice.empty() ? "default" : m->outputDevice) + " ch " +
             std::to_string(m->outputChannel + 1) + ", in " + (m->inputDevice.empty() ? "default" : m->inputDevice) + " ch " +
             std::to_string(m->inputChannel + 1) + "\n";
    if (!m->micCal.empty()) s += "Mic calibration: " + m->micCal.path + "\n";
    if (!m->cardCal.empty()) s += "Sound card calibration: " + m->cardCal.path + "\n";
    if (!m->notes.empty()) s += "\n" + m->notes;
    infoDialog(GTK_WINDOW(app.window), s);
}

void doDuplicate(App& app) {
    auto m = app.current();
    if (!m) return;
    Measurement c = *m;
    c.name += " copy";
    app.add(std::move(c));
}

void doInvert(App& app) {
    if (!app.current()) return;
    app.modify(app.selected, [](Measurement& x) { invertPolarity(x); });
    app.changed(false);
}

void doShift(App& app) {
    auto m = app.current();
    if (!m || !m->hasIr()) return;
    std::string v = "0";
    if (!askText(GTK_WINDOW(app.window), "Shift time zero", "Move t = 0 by (ms, positive = later):", v)) return;
    double ms = std::atof(v.c_str());
    app.modify(app.selected, [&](Measurement& x) { shiftTimeZero(x, ms); });
    app.changed(false);
}

void doT0Peak(App& app) {
    auto m = app.current();
    if (!m || !m->hasIr()) return;
    app.modify(app.selected, [](Measurement& x) { shiftTimeZero(x, x.peakMs()); });
    app.changed(false);
}

void doMinPhase(App& app) {
    auto m = app.current();
    if (!m) return;
    Measurement out;
    std::string err;
    if (!minimumPhaseVersion(*m, out, err)) errorDialog(GTK_WINDOW(app.window), err);
    else app.add(std::move(out));
}

void doRemove(App& app) {
    if (!app.current()) return;
    app.remove(app.selected);
}

void doRemoveAll(App& app) {
    if (app.ms.empty() || !confirm(GTK_WINDOW(app.window), "Remove all measurements?")) return;
    app.ms.clear();
    app.selected = -1;
    app.dirty = true;
    app.changed(true);
}

void doAbout(App& app) {
    infoDialog(GTK_WINDOW(app.window),
               std::string("EQ Magician ") + EQM_VERSION +
                   "\n\nRoom acoustics measurement, analysis and EQ.\nNative C++ / GTK 3, PipeWire, PulseAudio and PortAudio.\n\n"
                   "Graphs: scroll to zoom the frequency/time axis, Ctrl+scroll for the level axis, Shift+scroll to move it,\n"
                   "drag to pan, right-drag to zoom into a box, double-click to reset.\n\nLicensed under the GPL 3.0.");
}

GtkWidget* menuItem(GtkWidget* menu, const char* label, std::function<void()> cb, GtkAccelGroup* acc = nullptr,
                    guint key = 0, GdkModifierType mods = GDK_CONTROL_MASK) {
    GtkWidget* it = gtk_menu_item_new_with_mnemonic(label);
    connect(it, "activate", std::move(cb));
    if (acc && key) gtk_widget_add_accelerator(it, "activate", acc, key, mods, GTK_ACCEL_VISIBLE);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), it);
    return it;
}

void separator(GtkWidget* menu) { gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new()); }

GtkWidget* submenu(GtkWidget* bar, const char* label) {
    GtkWidget* top = gtk_menu_item_new_with_mnemonic(label);
    GtkWidget* menu = gtk_menu_new();
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(top), menu);
    gtk_menu_shell_append(GTK_MENU_SHELL(bar), top);
    return menu;
}

GtkWidget* buildMenu(App& app, GtkAccelGroup* acc) {
    GtkWidget* bar = gtk_menu_bar_new();
    GtkWidget* f = submenu(bar, "_File");
    menuItem(f, "_New session", [&app] {
        if (!confirmDiscard(app)) return;
        app.ms.clear();
        app.selected = -1;
        app.sessionPath.clear();
        app.dirty = false;
        app.changed(true);
    }, acc, GDK_KEY_n);
    menuItem(f, "_Open / import…", [&app] { doOpen(app); }, acc, GDK_KEY_o);
    menuItem(f, "_Save session", [&app] { doSave(app, false); }, acc, GDK_KEY_s);
    menuItem(f, "Save session _as…", [&app] { doSave(app, true); }, acc, GDK_KEY_s,
             GdkModifierType(GDK_CONTROL_MASK | GDK_SHIFT_MASK));
    separator(f);
    menuItem(f, "Export _frequency response…", [&app] { doExportFr(app); });
    menuItem(f, "Export _impulse response (WAV)…", [&app] { doExportIr(app); });
    menuItem(f, "Export _graph as PNG…", [&app] { doExportPng(app); }, acc, GDK_KEY_p);
    separator(f);
    menuItem(f, "_Quit", [&app] { gtk_window_close(GTK_WINDOW(app.window)); }, acc, GDK_KEY_q);

    GtkWidget* m = submenu(bar, "_Measurement");
    menuItem(m, "_Measure…", [&app] { showMeasureDialog(app); }, acc, GDK_KEY_m);
    menuItem(m, "IR _windows…", [&app] { showWindowsDialog(app); }, acc, GDK_KEY_w);
    menuItem(m, "_Info", [&app] { doInfo(app); }, acc, GDK_KEY_i);
    menuItem(m, "_Rename…", [&app] { doRename(app); }, acc, GDK_KEY_F2, GdkModifierType(0));
    menuItem(m, "_Notes…", [&app] { doNotes(app); });
    separator(m);
    menuItem(m, "_Duplicate", [&app] { doDuplicate(app); }, acc, GDK_KEY_d);
    menuItem(m, "_Invert polarity", [&app] { doInvert(app); });
    menuItem(m, "_Shift time zero…", [&app] { doShift(app); });
    menuItem(m, "Set time zero to the IR _peak", [&app] { doT0Peak(app); });
    menuItem(m, "Minimum _phase version", [&app] { doMinPhase(app); });
    separator(m);
    menuItem(m, "Re_move", [&app] { doRemove(app); }, acc, GDK_KEY_Delete, GdkModifierType(0));
    menuItem(m, "Remove _all", [&app] { doRemoveAll(app); });

    GtkWidget* t = submenu(bar, "_Tools");
    menuItem(t, "_SPL meter", [&app] { showSplMeter(app); });
    menuItem(t, "Signal _generator", [&app] { showGenerator(app); }, acc, GDK_KEY_g);
    menuItem(t, "_RTA (real time analyser)", [&app] { showRta(app); }, acc, GDK_KEY_r);
    menuItem(t, "_EQ", [&app] { showEqWindow(app); }, acc, GDK_KEY_e);
    menuItem(t, "_Alignment tool", [&app] { showAlignTool(app); });
    menuItem(t, "Trace _arithmetic and averages", [&app] { showArithmetic(app); });
    menuItem(t, "Room _simulator", [&app] { showRoomSim(app); });
    menuItem(t, "_Headphones (squig.link compare)", [&app] { showHeadphones(app); }, acc, GDK_KEY_h);
    separator(t);
    menuItem(t, "_Preferences…", [&app] { showPreferences(app); }, acc, GDK_KEY_comma);

    GtkWidget* h = submenu(bar, "_Help");
    menuItem(h, "_About and mouse help", [&app] { doAbout(app); });
    return bar;
}

GtkWidget* toolButton(const char* icon, const char* text, const char* tip, std::function<void()> cb) {
    GtkWidget* b = gtk_button_new();
    GtkWidget* box = vbox(2);
    gtk_box_pack_start(GTK_BOX(box), gtk_image_new_from_icon_name(icon, GTK_ICON_SIZE_LARGE_TOOLBAR), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), gtk_label_new(text), FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(b), box);
    gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
    gtk_widget_set_tooltip_text(b, tip);
    onClicked(b, std::move(cb));
    return b;
}

GtkWidget* buildToolbar(App& app) {
    // A flow box so the buttons wrap onto a second row in a narrow (tiled) window.
    GtkWidget* bar = gtk_flow_box_new();
    gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(bar), GTK_SELECTION_NONE);
    gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(bar), 30);
    gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(bar), 0);
    gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(bar), 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(bar), "eqm-toolbar");
    gtk_container_set_border_width(GTK_CONTAINER(bar), 2);
    auto add = [&](const char* icon, const char* text, const char* tip, std::function<void()> cb) {
        GtkWidget* b = toolButton(icon, text, tip, std::move(cb));
        gtk_flow_box_insert(GTK_FLOW_BOX(bar), b, -1);
        gtk_widget_set_can_focus(gtk_widget_get_parent(b), FALSE);
    };
    add("media-record", "Measure", "Measure a log sweep (Ctrl+M)", [&app] { showMeasureDialog(app); });
    add("document-open", "Open", "Open a session or import measurements (Ctrl+O)", [&app] { doOpen(app); });
    add("document-save", "Save", "Save the session (Ctrl+S)", [&app] { doSave(app, false); });
    add("audio-volume-high", "SPL Meter", "Sound level meter and input calibration", [&app] { showSplMeter(app); });
    add("audio-speakers", "Generator", "Signal generator (Ctrl+G)", [&app] { showGenerator(app); });
    add("utilities-system-monitor", "RTA", "Real time analyser (Ctrl+R)", [&app] { showRta(app); });
    add("multimedia-volume-control", "EQ", "Target curve and automatic EQ (Ctrl+E)", [&app] { showEqWindow(app); });
    add("object-flip-horizontal", "Align", "Time-align two measurements", [&app] { showAlignTool(app); });
    add("accessories-calculator", "Arithmetic", "Trace arithmetic and averages", [&app] { showArithmetic(app); });
    add("go-home", "Room Sim", "Room simulator (room modes)", [&app] { showRoomSim(app); });
    add("audio-headphones", "Headphones", "Compare headphones from squig.link databases, AutoEQ to targets (Ctrl+H)",
        [&app] { showHeadphones(app); });
    add("view-restore", "IR Windows", "Impulse response windows (Ctrl+W)", [&app] { showWindowsDialog(app); });
    add("preferences-system", "Preferences", "Audio devices, calibration, analysis", [&app] { showPreferences(app); });
    return bar;
}

GtkWidget* buildListPanel(App& app) {
    GtkWidget* box = vbox(4, 4);
    gtk_box_pack_start(GTK_BOX(box), heading("Measurements"), FALSE, FALSE, 0);
    app.list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(app.list), GTK_SELECTION_BROWSE);
    g_signal_connect(app.list, "row-selected", G_CALLBACK(+[](GtkListBox*, GtkListBoxRow* row, gpointer d) {
                         if (gListUpdating || !row) return;
                         static_cast<App*>(d)->select(gtk_list_box_row_get_index(row));
                     }),
                     &app);
    gtk_box_pack_start(GTK_BOX(box), scrolled(app.list), TRUE, TRUE, 0);
    GtkWidget* btns = hbox(4);
    gtk_box_pack_start(GTK_BOX(btns), iconButton("list-remove", "Remove the selected measurement (Delete)", [&app] { doRemove(app); }), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(btns), iconButton("document-edit", "Rename (F2)", [&app] { doRename(app); }), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(btns), iconButton("accessories-text-editor", "Notes", [&app] { doNotes(app); }), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(btns), iconButton("dialog-information", "Info (Ctrl+I)", [&app] { doInfo(app); }), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(btns), iconButton("edit-copy", "Duplicate (Ctrl+D)", [&app] { doDuplicate(app); }), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), btns, FALSE, FALSE, 0);
    gtk_widget_set_size_request(box, 250, -1);
    return box;
}

void buildMainWindow(App& app) {
    app.window = gOffscreen ? gtk_offscreen_window_new() : gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_default_size(GTK_WINDOW(app.window), 1280, 800);
    if (gOffscreen) {
        // EQM_SCREENSHOT_SIZE=WxH renders e.g. a half-width tiled window.
        int w = 1280, h = 800;
        if (const char* sz = g_getenv("EQM_SCREENSHOT_SIZE")) std::sscanf(sz, "%dx%d", &w, &h);
        gtk_widget_set_size_request(app.window, w, h);
        gtk_window_set_default_size(GTK_WINDOW(app.window), w, h);
    }
    gtk_window_set_icon_name(GTK_WINDOW(app.window), "eq-magician");
    GtkAccelGroup* acc = gtk_accel_group_new();
    gtk_window_add_accel_group(GTK_WINDOW(app.window), acc);
    GtkWidget* root = vbox(0);
    gtk_box_pack_start(GTK_BOX(root), buildMenu(app, acc), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), buildToolbar(app), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 0);
    GtkWidget* paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_paned_pack1(GTK_PANED(paned), buildListPanel(app), FALSE, FALSE);
    app.notebook = gtk_notebook_new();
    gtk_notebook_set_scrollable(GTK_NOTEBOOK(app.notebook), TRUE);
    app.views = createViews(app);
    for (auto& v : app.views) gtk_notebook_append_page(GTK_NOTEBOOK(app.notebook), v.widget, gtk_label_new(v.title.c_str()));
    g_signal_connect(app.notebook, "switch-page", G_CALLBACK(+[](GtkNotebook*, GtkWidget*, guint page, gpointer d) {
                         auto* a = static_cast<App*>(d);
                         if (page < a->views.size() && a->views[page].update) a->views[page].update();
                     }),
                     &app);
    gtk_paned_pack2(GTK_PANED(paned), app.notebook, TRUE, FALSE);
    gtk_box_pack_start(GTK_BOX(root), paned, TRUE, TRUE, 0);
    GtkWidget* sb = hbox(8);
    gtk_container_set_border_width(GTK_CONTAINER(sb), 3);
    app.status = label("Ready");
    app.statusRight = label("", true);
    gtk_label_set_ellipsize(GTK_LABEL(app.status), PANGO_ELLIPSIZE_END);
    gtk_box_pack_start(GTK_BOX(sb), app.status, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(sb), app.statusRight, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), sb, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(app.window), root);

    // Drag and drop of files onto the window.
    static GtkTargetEntry targets[] = {{const_cast<gchar*>("text/uri-list"), 0, 0}};
    gtk_drag_dest_set(app.window, GTK_DEST_DEFAULT_ALL, targets, 1, GDK_ACTION_COPY);
    g_signal_connect(app.window, "drag-data-received",
                     G_CALLBACK(+[](GtkWidget*, GdkDragContext*, gint, gint, GtkSelectionData* data, guint, guint, gpointer d) {
                         gchar** uris = gtk_selection_data_get_uris(data);
                         for (gchar** u = uris; u && *u; u++) {
                             gchar* path = g_filename_from_uri(*u, nullptr, nullptr);
                             if (path) static_cast<App*>(d)->openFile(path);
                             g_free(path);
                         }
                         g_strfreev(uris);
                     }),
                     &app);
    g_signal_connect(app.window, "delete-event", G_CALLBACK(+[](GtkWidget*, GdkEvent*, gpointer d) -> gboolean {
                         return confirmDiscard(*static_cast<App*>(d)) ? FALSE : TRUE;
                     }),
                     &app);
    g_signal_connect(app.window, "destroy", G_CALLBACK(gtk_main_quit), nullptr);
    updateTitle(app);
    app.updateStatusRight();
}

}  // namespace

void addDemoMeasurements(App& app) {
    // Left and right speaker in the simulated room, with a loopback timing reference.
    auto b = eqm::audio::makeSimBackend();
    for (int spk = 0; spk < 2; spk++) {
        eqm::audio::MeasureRequest r;
        r.outDevice = "sim-out";
        r.inDevice = "sim-in";
        r.outChannels = 3;
        r.inChannels = 2;
        r.settings = app.settings.measure;
        r.settings.sweep.sampleRate = 48000;
        r.settings.outChannel = spk == 0 ? 0 : 2;
        r.settings.inputs = {0};
        r.settings.timing = TimingRef::Loopback;
        r.settings.refOutChannel = 1;
        r.settings.refInChannel = 1;
        r.settings.window = app.settings.window;
        eqm::ProcessResult res;
        std::string err;
        if (!eqm::audio::runSweepMeasurement(*b, r, res, nullptr, err) || res.measurements.empty()) continue;
        Measurement m = res.measurements[0];
        m.name = spk == 0 ? "Demo left speaker" : "Demo right speaker";
        m.notes = "Simulated room (5.2 x 4.1 x 2.6 m) measured with the sim audio backend.";
        app.add(std::move(m), spk == 0);
    }
    app.dirty = false;
}

}  // namespace eqmgui

int main(int argc, char** argv) {
    using namespace eqmgui;
    App app;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--screenshot" && i + 1 < argc)
            app.opt.screenshotDir = argv[++i];
        else if (a == "--self-test" && i + 1 < argc)
            app.opt.selfTestDir = argv[++i];
        else if (a == "--demo")
            app.opt.demo = true;
        else if (a == "--version") {
            std::printf("eq-magician %s\n", EQM_VERSION);
            return 0;
        } else if (a == "--help" || a == "-h") {
            std::printf("Usage: eq-magician [--demo] [--screenshot DIR] [FILE...]\n"
                        "  FILE           session (.eqm), frequency response (.txt) or impulse response (.wav)\n"
                        "  --demo         start with simulated measurements\n"
                        "  --screenshot   render every view and tool window to DIR/*.png and exit\n"
                        "  --self-test    click through the GUI with the simulated audio backend (files go to DIR),\n"
                        "                 check the results and exit (0 = passed, 1 = failed, 77 = no display)\n");
            return 0;
        } else
            app.opt.files.push_back(a);
    }
    gOffscreen = !app.opt.screenshotDir.empty() || !app.opt.selfTestDir.empty();
    // Screenshot and test runs never touch the user's settings.
    if (gOffscreen) {
        std::string dir = !app.opt.selfTestDir.empty() ? app.opt.selfTestDir : app.opt.screenshotDir;
        g_mkdir_with_parents(dir.c_str(), 0755);
        g_setenv("XDG_CONFIG_HOME", (dir + "/config").c_str(), TRUE);
        g_setenv("XDG_CACHE_HOME", (dir + "/cache").c_str(), TRUE);
    }
    if (!gtk_init_check(&argc, &argv)) {
        std::fprintf(stderr, "eq-magician: cannot open a display\n");
        return gOffscreen ? 77 : 1;
    }
    g_set_prgname("eq-magician");
    g_set_application_name("EQ Magician");
    addCss();
    eqm::loadSettings(app.settings);
    if (gOffscreen) app.settings.backend = "sim";
    buildMainWindow(app);
    gtk_widget_show_all(app.window);
    for (const auto& f : app.opt.files) app.openFile(f);
    if (app.opt.demo || gOffscreen) addDemoMeasurements(app);
    app.changed(true);
    if (!app.opt.selfTestDir.empty()) return runSelfTest(app);
    if (gOffscreen) return runScreenshots(app);
    gtk_main();
    app.backend.reset();
    eqm::saveSettings(app.settings);
    return 0;
}
