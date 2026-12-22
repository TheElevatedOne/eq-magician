// Shared state of the eq-magician GUI.
#pragma once

#include <gtk/gtk.h>

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "audio.hpp"
#include "measurement.hpp"
#include "settings.hpp"

namespace eqmgui {

using MeasPtr = std::shared_ptr<const eqm::Measurement>;

struct View {
    std::string name, title;
    GtkWidget* widget = nullptr;
    std::function<void()> update;              // recompute and redraw
    std::function<bool(const std::string&)> png;  // render the graph to a file
    std::function<bool()> hasData;                // the graph shows something (self test)
};

struct Options {
    std::string screenshotDir;  // render every view and tool window to PNG files and exit
    std::string selfTestDir;    // drive the GUI against the simulator, check the results and exit
    bool demo = false;          // start with simulated measurements
    std::vector<std::string> files;  // sessions / measurements to open
};

struct App {
    Options opt;
    eqm::AppSettings settings;
    // Measurements are immutable once shared: edits replace the pointer (see modify()), so worker
    // threads can keep using the version they were given.
    std::vector<MeasPtr> ms;
    int selected = -1;
    std::string sessionPath;
    bool dirty = false;

    GtkWidget* window = nullptr;
    GtkWidget* list = nullptr;
    GtkWidget* notebook = nullptr;
    GtkWidget* status = nullptr;
    GtkWidget* statusRight = nullptr;
    std::vector<View> views;
    std::map<std::string, GtkWidget*> tools;  // open tool windows by name

    std::unique_ptr<eqm::audio::Backend> backend;
    std::string backendName;
    // Listeners (tool windows) notified when the measurement list or selection changes.
    std::map<int, std::function<void()>> listeners;
    int nextListener = 1;

    // Audio backend for the current settings (created on demand). nullptr + err on failure.
    eqm::audio::Backend* audio(std::string& err);
    void resetAudio();

    MeasPtr current() const { return selected >= 0 && selected < int(ms.size()) ? ms[size_t(selected)] : nullptr; }
    void add(eqm::Measurement m, bool select = true);
    void modify(int index, const std::function<void(eqm::Measurement&)>& fn);
    void remove(int index);
    void select(int index);
    void changed(bool listChanged = true);  // refresh list, views and listeners
    void refreshViews();
    void refreshList();
    void setStatus(const std::string& s);
    void updateStatusRight();
    int listen(std::function<void()> fn);
    void unlisten(int id);
    std::string nextName() const;

    // Session files.
    bool openFile(const std::string& path);
    bool saveSession(const std::string& path);
};

// Run work() on a worker thread and done(result) on the GTK main loop. Results of superseded
// requests (an older generation of the same token) are dropped.
template <class T>
void runAsync(std::shared_ptr<int> token, std::function<T()> work, std::function<void(T&)> done) {
    int gen = ++*token;
    std::thread([token, gen, work = std::move(work), done = std::move(done)]() mutable {
        struct Ctx {
            std::shared_ptr<int> token;
            int gen;
            T result;
            std::function<void(T&)> done;
        };
        auto* ctx = new Ctx{token, gen, work(), std::move(done)};
        g_idle_add(
            [](gpointer d) -> gboolean {
                auto* c = static_cast<Ctx*>(d);
                if (*c->token == c->gen) c->done(c->result);
                delete c;
                return G_SOURCE_REMOVE;
            },
            ctx);
    }).detach();
}

std::vector<View> createViews(App& app);

// Windows and dialogs.
void showMeasureDialog(App& app);
void showPreferences(App& app);
void showSplMeter(App& app);
void showGenerator(App& app);
void showRta(App& app);
void showEqWindow(App& app);
void showAlignTool(App& app);
void showArithmetic(App& app);
void showRoomSim(App& app);
void showWindowsDialog(App& app);
void showHeadphones(App& app);
// Headphones window hooks for the self test.
void hpLoadLocation(GtkWidget* win, const std::string& location);
int hpAddFirst(GtkWidget* win, const std::string& query);
size_t hpGraphCount(GtkWidget* win);
size_t hpEqCount(GtkWidget* win, size_t i);
void hpSelectTarget(GtkWidget* win, const std::string& id);
void hpAutoEq(GtkWidget* win, size_t i);
void hpSetDisplay(GtkWidget* win, int mode);
// Opens (or raises) a tool window; returns false if it was already open.
bool registerTool(App& app, const std::string& name, GtkWidget* win, std::function<void()> onClose = nullptr);

// Demo / screenshot helpers.
void addDemoMeasurements(App& app);
int runScreenshots(App& app);
int runSelfTest(App& app);

}  // namespace eqmgui
