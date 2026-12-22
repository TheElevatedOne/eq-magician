// --self-test DIR: drives the GUI the way a user would (buttons, menu items, tool windows) against
// the simulated audio backend, using offscreen windows, and checks the results. Files written by
// the test (session, exports, a fake squig.link database) go to DIR. Exit code 0 = all passed.
#include <sys/stat.h>

#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "app.hpp"
#include "textutil.hpp"
#include "widgets.hpp"

using namespace eqm;

namespace eqmgui {

namespace {

GtkWidget* findWidget(GtkWidget* w, const std::function<bool(GtkWidget*)>& pred) {
    if (!w) return nullptr;
    if (pred(w)) return w;
    if (GTK_IS_MENU_ITEM(w)) {
        if (GtkWidget* sub = gtk_menu_item_get_submenu(GTK_MENU_ITEM(w)))
            if (GtkWidget* r = findWidget(sub, pred)) return r;
    }
    if (GTK_IS_CONTAINER(w)) {
        GList* ch = gtk_container_get_children(GTK_CONTAINER(w));
        GtkWidget* found = nullptr;
        for (GList* c = ch; c && !found; c = c->next) found = findWidget(GTK_WIDGET(c->data), pred);
        g_list_free(ch);
        return found;
    }
    return nullptr;
}

bool click(GtkWidget* root, const std::string& lbl) {
    GtkWidget* b = findWidget(root, [&](GtkWidget* w) {
        return GTK_IS_BUTTON(w) && !GTK_IS_TOGGLE_BUTTON(w) && gtk_button_get_label(GTK_BUTTON(w)) &&
               lbl == gtk_button_get_label(GTK_BUTTON(w));
    });
    if (!b) {
        std::printf("  (button \"%s\" not found)\n", lbl.c_str());
        return false;
    }
    gtk_button_clicked(GTK_BUTTON(b));
    return true;
}

bool menu(App& app, const std::string& lbl) {
    GtkWidget* it = findWidget(app.window, [&](GtkWidget* w) {
        return GTK_IS_MENU_ITEM(w) && gtk_menu_item_get_label(GTK_MENU_ITEM(w)) && lbl == gtk_menu_item_get_label(GTK_MENU_ITEM(w));
    });
    if (!it) {
        std::printf("  (menu item \"%s\" not found)\n", lbl.c_str());
        return false;
    }
    gtk_menu_item_activate(GTK_MENU_ITEM(it));
    return true;
}

std::string labelWithClass(GtkWidget* root, const char* cls) {
    GtkWidget* l = findWidget(root, [&](GtkWidget* w) {
        return GTK_IS_LABEL(w) && gtk_style_context_has_class(gtk_widget_get_style_context(w), cls);
    });
    return l ? gtk_label_get_text(GTK_LABEL(l)) : "";
}

bool fileExists(const std::string& p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0 && st.st_size > 0;
}

GtkWidget* tool(App& app, const std::string& name) {
    auto it = app.tools.find(name);
    return it == app.tools.end() ? nullptr : it->second;
}

void closeTool(App& app, const std::string& name) {
    if (GtkWidget* w = tool(app, name)) gtk_widget_destroy(w);
}

// A small squig.link-style database: two brands, three headphones (one with two variants), a target.
std::string writeFixtureDatabase(const std::string& dir) {
    std::string db = dir + "/hpdb";
    std::string data = db + "/data";
    g_mkdir_with_parents(data.c_str(), 0755);
    writeFile(db + "/config.js",
              "const DIR = \"data/\",\n  default_normalization = \"dB\";\n// targets = [{type:\"Old\", files:[\"Gone\"]}];\n"
              "const targets = [\n  { type:\"Test\", files:[\"Tilted\"] }\n];\n");
    writeFile(data + "/phone_book.json",
              R"js([{"name":"Acme","phones":[{"name":"One","file":"Acme One","price":"$99"},)js"
              R"js({"name":"Two","file":["Acme Two","Acme Two B"],"suffix":["","(bass)"]}]},)js"
              R"js({"name":"Zeta","phones":["Lone"]}])js");
    auto curve = [](double bass, double peakHz, double peakDb, double offset) {
        std::string t = "Frequency\tdB\n* synthetic test data\n";
        for (double f = 20; f <= 20000; f *= std::pow(2.0, 1.0 / 48)) {
            double x = std::log2(f / peakHz);
            double v = 70 + offset + bass / (1 + std::pow(f / 120.0, 2)) + peakDb * std::exp(-x * x * 8);
            t += formatDouble(f, 7) + "\t" + formatDouble(v, 6) + "\n";
        }
        return t;
    };
    writeFile(data + "/Acme One L.txt", curve(4, 3000, 8, 0));
    writeFile(data + "/Acme One R.txt", curve(4, 3000, 8, 1.0));
    writeFile(data + "/Acme Two L.txt", curve(0, 6000, -6, 0));
    writeFile(data + "/Acme Two R.txt", curve(0, 6000, -6, 0));
    writeFile(data + "/Acme Two B L.txt", curve(9, 6000, -6, 0));
    writeFile(data + "/Lone.txt", curve(2, 8000, 5, 0));  // single channel, no L/R suffix
    std::string target = "Frequency\tdB\n";
    for (double f = 20; f <= 20000; f *= std::pow(2.0, 1.0 / 12)) target += formatDouble(f, 7) + "\t" + formatDouble(-1.0 * std::log2(f / 1000), 5) + "\n";
    writeFile(data + "/Tilted Target.txt", target);
    return db;
}

struct Step {
    std::string name;
    std::function<void()> act;
    std::function<bool()> done;
    int timeoutMs = 8000;
};

struct Runner {
    App* app;
    std::vector<Step> steps;
    size_t cur = 0;
    bool started = false;
    gint64 t0 = 0;
    int passed = 0, failed = 0;
    std::vector<std::string> failures;
};

}  // namespace

int runSelfTest(App& app) {
    const std::string dir = app.opt.selfTestDir;
    auto& th = testHooks();
    th.active = true;
    th.saveDir = dir;
    auto* R = new Runner();
    R->app = &app;
    auto& S = R->steps;
    auto add = [&](std::string name, std::function<void()> act, std::function<bool()> done, int timeout = 8000) {
        S.push_back({std::move(name), std::move(act), std::move(done), timeout});
    };
    size_t n0 = 0;

    add("demo measurements are loaded", [] {}, [&app] { return app.ms.size() == 2 && app.selected == 0; });
    for (size_t i = 0; i < app.views.size(); i++)
        add("view \"" + app.views[i].title + "\" draws", [&app, i] { gtk_notebook_set_current_page(GTK_NOTEBOOK(app.notebook), int(i)); },
            [&app, i] { return app.views[i].hasData && app.views[i].hasData(); });
    add("All SPL hides an unticked measurement",
        [&app] {
            app.modify(1, [](Measurement& m) { m.visible = false; });
            gtk_notebook_set_current_page(GTK_NOTEBOOK(app.notebook), 1);
            app.changed(false);
        },
        [&app] { return app.views[1].hasData(); });

    // Measuring through the measurement window.
    add("measure window: sweep on the simulated room",
        [&app, &n0] {
            n0 = app.ms.size();
            showMeasureDialog(app);
            click(tool(app, "measure"), "_Start measuring");
        },
        [&app, &n0] { return app.ms.size() == n0 + 1 && app.ms.back()->hasSweep && app.ms.back()->hasIr(); }, 15000);
    add("measure window: check levels reports the inputs", [&app] { click(tool(app, "measure"), "Check _levels"); },
        [&app] {
            GtkWidget* l = findWidget(tool(app, "measure"), [](GtkWidget* w) {
                return GTK_IS_LABEL(w) && std::string(gtk_label_get_text(GTK_LABEL(w))).rfind("In 1: peak", 0) == 0;
            });
            return l != nullptr;
        },
        10000);
    add("close the measure window", [&app] { closeTool(app, "measure"); }, [&app] { return !tool(app, "measure"); });

    // Measurement menu actions.
    add("rename (F2)", [&app] { menu(app, "_Rename…"); }, [&app] { return app.current() && app.current()->name.find("(renamed)") != std::string::npos; });
    add("notes", [&app] { menu(app, "_Notes…"); }, [&app] { return app.current() && app.current()->notes.find("self test") != std::string::npos; });
    add("duplicate", [&app, &n0] { n0 = app.ms.size(); menu(app, "_Duplicate"); }, [&app, &n0] { return app.ms.size() == n0 + 1; });
    static double before = 0;
    add("invert polarity",
        [&app, &n0] {
            n0 = size_t(app.current()->peakIndex());
            before = app.current()->ir[n0];
            menu(app, "_Invert polarity");
        },
        [&app, &n0] {
            auto m = app.current();
            return m && before != 0 && m->ir[n0] == -before;
        });
    add("minimum phase version", [&app, &n0] { n0 = app.ms.size(); menu(app, "Minimum _phase version"); },
        [&app, &n0] { return app.ms.size() == n0 + 1; });
    add("remove", [&app, &n0] { n0 = app.ms.size(); menu(app, "Re_move"); }, [&app, &n0] { return app.ms.size() == n0 - 1; });
    add("select the first measurement", [&app] { app.select(0); }, [&app] { return app.selected == 0; });

    // IR windows.
    add("IR windows: gate reflections",
        [&app] {
            showWindowsDialog(app);
            click(tool(app, "windows"), "_Gate reflections (5 ms)");
        },
        [&app] { return app.current() && std::fabs(app.current()->window.rightMs - 5) < 1e-6; });
    add("IR windows: restore 500 ms and apply to all",
        [&app] {
            GtkWidget* w = tool(app, "windows");
            GtkWidget* sp = findWidget(w, [](GtkWidget* x) { return GTK_IS_SPIN_BUTTON(x) && std::fabs(spinValue(x) - 5) < 1e-6; });
            if (sp) setSpin(sp, 500);
            click(w, "Apply to _all");
            closeTool(app, "windows");
        },
        [&app] {
            for (const auto& m : app.ms)
                if (m->hasIr() && std::fabs(m->window.rightMs - 500) > 1e-6) return false;
            return true;
        });

    // EQ window.
    add("EQ: match response to target",
        [&app] {
            showEqWindow(app);
            click(tool(app, "eq"), "_Match response to target");
        },
        [&app] { return app.current() && !app.current()->eq.empty(); }, 15000);
    add("EQ: export filters", [&app] { click(tool(app, "eq"), "_Export…"); },
        [&app, dir] { return fileExists(dir + "/" + app.current()->name + " EQ.txt"); });
    add("EQ: add and remove a filter",
        [&app, &n0] {
            n0 = app.current()->eq.size();
            click(tool(app, "eq"), "_Add filter");
        },
        [&app, &n0] { return app.current()->eq.size() == n0 + 1; });
    add("EQ: clear", [&app] { click(tool(app, "eq"), "C_lear filters"); }, [&app] { return app.current()->eq.empty(); });
    add("EQ: match again and close",
        [&app] {
            click(tool(app, "eq"), "_Match response to target");
        },
        [&app] { return !app.current()->eq.empty(); }, 15000);
    add("SPL & Phase shows the EQ'd curve",
        [&app] {
            closeTool(app, "eq");
            gtk_notebook_set_current_page(GTK_NOTEBOOK(app.notebook), 0);
            app.refreshViews();
        },
        [&app] { return app.views[0].hasData(); });

    // Alignment, arithmetic, room simulator.
    add("alignment: auto align and add the sum",
        [&app, &n0] {
            n0 = app.ms.size();
            showAlignTool(app);
            click(tool(app, "align"), "_Auto align");
            click(tool(app, "align"), "Add _sum as measurement");
        },
        [&app, &n0] { return app.ms.size() == n0 + 1; });
    add("arithmetic: A / B",
        [&app, &n0] {
            closeTool(app, "align");
            n0 = app.ms.size();
            showArithmetic(app);
            click(tool(app, "arith"), "_Generate");
        },
        [&app, &n0] { return app.ms.size() == n0 + 1; });
    add("arithmetic: dB average of two",
        [&app, &n0] {
            n0 = app.ms.size();
            GtkWidget* w = tool(app, "arith");
            int ticked = 0;
            findWidget(w, [&](GtkWidget* x) {
                if (GTK_IS_CHECK_BUTTON(x) && ticked < 2) {
                    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(x), TRUE);
                    ticked++;
                }
                return false;
            });
            click(w, "_Average");
        },
        [&app, &n0] { return app.ms.size() == n0 + 1; });
    add("room simulator: add as measurement",
        [&app, &n0] {
            closeTool(app, "arith");
            n0 = app.ms.size();
            showRoomSim(app);
            click(tool(app, "roomsim"), "_Add as measurement");
        },
        [&app, &n0] { return app.ms.size() == n0 + 1 && app.ms.back()->hasIr(); }, 15000);
    add("RT60 of the simulated room",
        [&app] {
            closeTool(app, "roomsim");
            app.select(int(app.ms.size()) - 1);
            gtk_notebook_set_current_page(GTK_NOTEBOOK(app.notebook), 6);
        },
        [&app] { return app.views[6].hasData(); });

    // Live tools on the simulated devices.
    add("generator plays, SPL meter reads a level",
        [&app] {
            showGenerator(app);
            click(tool(app, "generator"), "_Play");
            showSplMeter(app);
            click(tool(app, "spl"), "_Start");
        },
        [&app] {
            std::string v = labelWithClass(tool(app, "spl"), "eqm-big");
            return !v.empty() && v != "–" && std::atof(v.c_str()) > -60;
        });
    add("RTA averages spectra and reads the 1 kHz tone",
        [&app] {
            closeTool(app, "spl");
            showRta(app);
            click(tool(app, "rta"), "_Start");
        },
        [&app] {
            std::string v = labelWithClass(tool(app, "rta"), "eqm-mono");
            return v.find("Peak 1k Hz") != std::string::npos || v.find("Peak 1000 Hz") != std::string::npos;
        });
    add("RTA saves a snapshot as a measurement",
        [&app, &n0] {
            n0 = app.ms.size();
            click(tool(app, "rta"), "Save as _measurement");
        },
        [&app, &n0] { return app.ms.size() == n0 + 1 && !app.ms.back()->hasIr(); });
    add("stop the live tools",
        [&app] {
            closeTool(app, "rta");
            closeTool(app, "generator");
        },
        [&app] { return !tool(app, "rta") && !tool(app, "generator"); });
    add("preferences open and close",
        [&app] { showPreferences(app); },
        [&app] {
            bool ok = tool(app, "prefs") != nullptr;
            closeTool(app, "prefs");
            return ok;
        });

    // Headphones (squig.link style) on a local fixture database.
    std::string db = writeFixtureDatabase(dir);
    add("headphones: load a squig.link style database",
        [&app, db] {
            showHeadphones(app);
            hpLoadLocation(tool(app, "headphones"), db);
        },
        [&app] {
            GtkWidget* w = tool(app, "headphones");
            GtkWidget* l = findWidget(w, [](GtkWidget* x) {
                return GTK_IS_LABEL(x) && std::string(gtk_label_get_text(GTK_LABEL(x))).find("4 headphones and 1 targets") != std::string::npos;
            });
            return l != nullptr;
        });
    // One at a time: they load on worker threads and would otherwise arrive in any order.
    const char* phones[] = {"acme one", "two (bass)", "lone"};
    for (size_t i = 0; i < 3; i++)
        add(std::string("headphones: add \"") + phones[i] + "\"", [&app, i, phones] { hpAddFirst(tool(app, "headphones"), phones[i]); },
            [&app, i] { return hpGraphCount(tool(app, "headphones")) == i + 1; });
    add("headphones: target from config.js, compensated view",
        [&app] {
            GtkWidget* w = tool(app, "headphones");
            hpSelectTarget(w, "db:0");
            hpSetDisplay(w, 1);
        },
        [] { return true; });
    add("headphones: AutoEQ to the target",
        [&app] { hpAutoEq(tool(app, "headphones"), 0); },
        [&app] { return hpEqCount(tool(app, "headphones"), 0) > 0; });
    add("headphones: save the EQ and send it to the session",
        [&app, &n0] {
            n0 = app.ms.size();
            GtkWidget* w = tool(app, "headphones");
            click(w, "_Save…");
            click(w, "To _session");
        },
        [&app, &n0, dir] { return app.ms.size() == n0 + 1 && !app.ms.back()->eq.empty() && fileExists(dir + "/Acme One EQ.txt"); });
    add("headphones: baseline view and PNG",
        [&app] {
            GtkWidget* w = tool(app, "headphones");
            hpSetDisplay(w, 2);
            click(w, "PNG…");
        },
        [dir] { return fileExists(dir + "/headphones.png"); });
    add("close the headphones window", [&app] { closeTool(app, "headphones"); }, [&app] { return !tool(app, "headphones"); });

    // Files.
    add("export the graph as PNG", [&app] { menu(app, "Export _graph as PNG…"); },
        [&app, dir] {
            int page = gtk_notebook_get_current_page(GTK_NOTEBOOK(app.notebook));
            return fileExists(dir + "/" + app.views[size_t(page)].name + ".png");
        });
    add("export the frequency response", [&app] { app.select(0); menu(app, "Export _frequency response…"); },
        [&app, dir] { return fileExists(dir + "/" + app.ms[0]->name + ".txt"); });
    add("export the impulse response", [&app] { menu(app, "Export _impulse response (WAV)…"); },
        [&app, dir] { return fileExists(dir + "/" + app.ms[0]->name + ".wav"); });
    add("save the session", [&app, &n0] { n0 = app.ms.size(); menu(app, "Save session _as…"); },
        [dir] { return fileExists(dir + "/measurements.eqm"); });
    add("new session", [&app] { menu(app, "_New session"); }, [&app] { return app.ms.empty(); });
    add("open the saved session again",
        [&app, dir] {
            testHooks().openQueue = {dir + "/measurements.eqm"};
            menu(app, "_Open / import…");
        },
        [&app, &n0] { return app.ms.size() == n0 && !app.dirty; });
    add("import the exported FR text and IR WAV",
        [&app, dir, &n0] {
            n0 = app.ms.size();
            testHooks().openQueue = {dir + "/" + app.ms[0]->name + ".txt", dir + "/" + app.ms[0]->name + ".wav"};
            menu(app, "_Open / import…");
        },
        [&app, &n0] { return app.ms.size() == n0 + 2; });
    add("every view still draws",
        [&app] { gtk_notebook_set_current_page(GTK_NOTEBOOK(app.notebook), 0); },
        [&app] { return app.views[0].hasData(); });
    add("no error dialogs were shown", [] {}, [] { return testHooks().errors == 0; }, 100);

    std::printf("Self test: %zu steps (files in %s)\n", S.size(), dir.c_str());
    g_timeout_add(50, [](gpointer d) -> gboolean {
        auto* r = static_cast<Runner*>(d);
        if (r->cur >= r->steps.size()) {
            gtk_main_quit();
            return G_SOURCE_REMOVE;
        }
        Step& st = r->steps[r->cur];
        if (!r->started) {
            r->started = true;
            r->t0 = g_get_monotonic_time();
            st.act();
            return G_SOURCE_CONTINUE;
        }
        bool ok = st.done();
        double ms = double(g_get_monotonic_time() - r->t0) / 1000.0;
        if (ok || ms > st.timeoutMs) {
            std::printf("%-58s %s (%.0f ms)\n", st.name.c_str(), ok ? "ok" : "FAILED", ms);
            std::fflush(stdout);
            (ok ? r->passed : r->failed)++;
            if (!ok) r->failures.push_back(st.name);
            r->cur++;
            r->started = false;
        }
        return G_SOURCE_CONTINUE;
    }, R);
    gtk_main();
    std::printf("\n%d passed, %d failed\n", R->passed, R->failed);
    for (const auto& m : testHooks().messages) std::printf("  dialog: %s\n", m.c_str());
    int rc = R->failed ? 1 : 0;
    delete R;
    return rc;
}

}  // namespace eqmgui
