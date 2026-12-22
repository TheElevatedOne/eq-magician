// --screenshot DIR: renders the main window with every view and each tool window to PNG files,
// using offscreen windows (nothing is shown on screen), then exits. Used for documentation and to
// check the layout without a person clicking through the GUI.
#include <cstdio>
#include <functional>
#include <vector>

#include "app.hpp"
#include "textutil.hpp"
#include "widgets.hpp"

namespace eqmgui {

namespace {

struct Shots {
    App* app;
    std::vector<std::function<void()>> steps;
    size_t next = 0;
    int written = 0, failed = 0;
};

bool savePng(GtkWidget* win, const std::string& path) {
    cairo_surface_t* s = gtk_offscreen_window_get_surface(GTK_OFFSCREEN_WINDOW(win));
    if (!s) return false;
    return cairo_surface_write_to_png(s, path.c_str()) == CAIRO_STATUS_SUCCESS;
}

}  // namespace

int runScreenshots(App& app) {
    auto* sh = new Shots{&app, {}, 0, 0, 0};
    const std::string dir = app.opt.screenshotDir;
    g_mkdir_with_parents(dir.c_str(), 0755);
    auto shoot = [sh, dir](GtkWidget* w, const std::string& name) {
        std::string p = dir + "/" + name + ".png";
        if (w && savePng(w, p)) {
            sh->written++;
            std::printf("wrote %s\n", p.c_str());
        } else {
            sh->failed++;
            std::printf("FAILED %s\n", p.c_str());
        }
    };
    for (size_t i = 0; i < app.views.size(); i++) {
        sh->steps.push_back([&app, i] { gtk_notebook_set_current_page(GTK_NOTEBOOK(app.notebook), int(i)); });
        sh->steps.push_back([&app, i, shoot] { shoot(app.window, "main-" + app.views[i].name); });
    }
    struct Tool {
        const char* name;
        void (*open)(App&);
        const char* click;  // button to press after opening ("" = none)
        bool keep;          // leave open (the generator keeps playing for the RTA and SPL meter)
    };
    const Tool tools[] = {{"measure", showMeasureDialog, "", false},
                          {"prefs", showPreferences, "", false},
                          {"generator", showGenerator, "_Play", true},
                          {"spl", showSplMeter, "_Start", false},
                          {"rta", showRta, "_Start", false},
                          {"eq", showEqWindow, "_Match response to target", false},
                          {"align", showAlignTool, "_Auto align", false},
                          {"arith", showArithmetic, "", false},
                          {"roomsim", showRoomSim, "", false},
                          {"windows", showWindowsDialog, "", false},
                          {"headphones", showHeadphones, "", false}};
    for (const auto& t : tools) {
        std::string name = t.name, click = t.click;
        auto open = t.open;
        bool keep = t.keep;
        sh->steps.push_back([&app, open] { open(app); });
        if (!click.empty()) {
            sh->steps.push_back([&app, name, click] {
                std::function<void(GtkWidget*)> find = [&](GtkWidget* x) {
                    if (GTK_IS_BUTTON(x) && gtk_button_get_label(GTK_BUTTON(x)) && click == gtk_button_get_label(GTK_BUTTON(x)))
                        gtk_button_clicked(GTK_BUTTON(x));
                    else if (GTK_IS_CONTAINER(x)) {
                        GList* ch = gtk_container_get_children(GTK_CONTAINER(x));
                        for (GList* c = ch; c; c = c->next) find(GTK_WIDGET(c->data));
                        g_list_free(ch);
                    }
                };
                auto it = app.tools.find(name);
                if (it != app.tools.end()) find(it->second);
            });
            // Live windows need a few seconds of (simulated) audio.
            for (int i = 0; i < 3; i++) sh->steps.push_back([] {});
        }
        sh->steps.push_back([&app, name, shoot, keep] {
            auto it = app.tools.find(name);
            shoot(it == app.tools.end() ? nullptr : it->second, "tool-" + name);
            if (it != app.tools.end() && !keep) gtk_widget_destroy(it->second);
        });
    }
    // Optional: a headphone comparison from a real database (EQM_SCREENSHOT_HP=URL or folder,
    // EQM_SCREENSHOT_PHONES="query;query", EQM_SCREENSHOT_TARGET="db:N").
    if (const char* loc = g_getenv("EQM_SCREENSHOT_HP")) {
        std::string l = loc;
        std::string phones = g_getenv("EQM_SCREENSHOT_PHONES") ? g_getenv("EQM_SCREENSHOT_PHONES") : "";
        std::string target = g_getenv("EQM_SCREENSHOT_TARGET") ? g_getenv("EQM_SCREENSHOT_TARGET") : "";
        sh->steps.push_back([&app, l] {
            showHeadphones(app);
            hpLoadLocation(app.tools["headphones"], l);
        });
        for (int i = 0; i < 4; i++) sh->steps.push_back([] {});
        for (const auto& q : eqm::split(phones, ';')) {
            if (q.empty()) continue;
            sh->steps.push_back([&app, q] { hpAddFirst(app.tools["headphones"], q); });
            sh->steps.push_back([] {});
        }
        sh->steps.push_back([&app, target] {
            if (!target.empty()) hpSelectTarget(app.tools["headphones"], target);
        });
        sh->steps.push_back([&app] { hpAutoEq(app.tools["headphones"], 0); });
        sh->steps.push_back([&app, shoot] { shoot(app.tools["headphones"], "tool-headphones-db"); });
    }
    sh->steps.push_back([&app] {
        auto copy = app.tools;
        for (auto& [n, w] : copy) gtk_widget_destroy(w);
    });
    sh->steps.push_back([] { gtk_main_quit(); });
    g_timeout_add(800, [](gpointer d) -> gboolean {
        auto* s = static_cast<Shots*>(d);
        if (s->next < s->steps.size()) s->steps[s->next++]();
        return s->next < s->steps.size() ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE;
    }, sh);
    gtk_main();
    int rc = sh->failed ? 1 : 0;
    std::printf("%d screenshots written, %d failed\n", sh->written, sh->failed);
    delete sh;
    return rc;
}

}  // namespace eqmgui
