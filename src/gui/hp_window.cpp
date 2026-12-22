// Headphones window: squig.link style frequency response comparison. Browse a squig.link /
// CrinGraph database (or a local folder), overlay headphones, pick and adjust a target, normalise,
// show raw / compensated / baseline-relative curves, check channel imbalance and AutoEQ to the target.
#include <algorithm>
#include <cmath>

#include "analysis.hpp"
#include "app.hpp"
#include "headphones.hpp"
#include "io.hpp"
#include "plot.hpp"
#include "textutil.hpp"
#include "widgets.hpp"

using namespace eqm;

namespace eqmgui {

namespace {

struct HpGraph {
    HpCurve curve;
    uint32_t color = 0;
    double offset = 0;
    bool hidden = false;
    std::vector<FilterSpec> eq;
    double eqRate = 48000;
};

struct HpState {
    App* app;
    GtkWidget *win, *location, *search, *tree, *target, *tilt, *bass, *treble, *smoothing, *normMode, *normDb, *normHz,
        *display, *baseline, *channel, *range, *active, *status, *eqFrom, *eqTo, *eqFilters, *eqBoost, *format, *eqText,
        *measCombo;
    GtkTreeStore* store;
    HpDatabase db;
    std::vector<HpGraph> graphs;
    std::vector<double> targetRaw;  // on hpGrid(), empty = no target
    std::string targetName;
    std::vector<std::pair<std::string, std::vector<double>>> fileTargets;
    std::unique_ptr<Plot> plot;
    std::shared_ptr<int> token = std::make_shared<int>(0), loadToken = std::make_shared<int>(0);
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);  // false once the window is closed
    int listener = 0;
    int eqShown = -1;
    bool loading = false;
};

uint32_t graphColor(size_t i) {
    static const uint32_t pal[] = {0x1f77b4, 0xe8590c, 0x2f9e44, 0xd6336c, 0x7048e8, 0x0c8599, 0xf59f00, 0xae3ec9};
    return pal[i % 8];
}

void setStatus(HpState& s, const std::string& t) { gtk_label_set_text(GTK_LABEL(s.status), t.c_str()); }

double smoothingOct(HpState& s) {
    static const double o[] = {0, 1.0 / 48, 1.0 / 24, 1.0 / 12, 1.0 / 6, 1.0 / 3};
    int i = comboIndex(s.smoothing);
    return i >= 0 && i < 6 ? o[i] : 0;
}

HpChannel channelOf(HpState& s, int forBoth = 0) {
    int c = comboIndex(s.channel);
    if (c == 1) return HpChannel::Left;
    if (c == 2) return HpChannel::Right;
    if (c == 3) return forBoth ? HpChannel::Right : HpChannel::Left;
    return HpChannel::Average;
}

// Smoothed, normalised curve of a graph (with its offset).
std::vector<double> processed(HpState& s, const HpGraph& g, HpChannel ch) {
    auto d = smoothDb(channelCurve(g.curve, ch), smoothingOct(s));
    HpNorm mode = comboIndex(s.normMode) == 0 ? HpNorm::AtFrequency : HpNorm::Level;
    // Normalise on the channel average so both channels keep their relative level.
    auto avg = smoothDb(channelCurve(g.curve, HpChannel::Average), smoothingOct(s));
    double off = normalisationOffset(avg, mode, spinValue(s.normHz), spinValue(s.normDb)) + g.offset;
    for (auto& v : d) v += off;
    return d;
}

std::vector<double> processedTarget(HpState& s) {
    if (s.targetRaw.empty()) return {};
    TargetAdjust a;
    a.tiltDbPerOct = spinValue(s.tilt);
    a.bassDb = spinValue(s.bass);
    a.trebleDb = spinValue(s.treble);
    auto t = adjustTarget(s.targetRaw, a);
    HpNorm mode = comboIndex(s.normMode) == 0 ? HpNorm::AtFrequency : HpNorm::Level;
    double off = normalisationOffset(t, mode, spinValue(s.normHz), spinValue(s.normDb));
    for (auto& v : t) v += off;
    return t;
}

void redraw(HpState& s) {
    if (s.loading) return;
    const auto& grid = hpGrid();
    auto target = processedTarget(s);
    int mode = comboIndex(s.display);  // 0 raw, 1 compensated, 2 baseline
    std::vector<double> ref(grid.size(), 0.0);
    bool haveRef = true;
    if (mode == 1) {
        if (target.empty()) haveRef = false;
        else ref = target;
    } else if (mode == 2) {
        int b = comboIndex(s.baseline);
        if (b >= 0 && b < int(s.graphs.size()))
            ref = processed(s, s.graphs[size_t(b)], HpChannel::Average);
        else
            haveRef = false;
    }
    if (mode != 0 && !haveRef) mode = 0;
    auto rel = [&](std::vector<double> v) {
        if (mode != 0)
            for (size_t i = 0; i < v.size(); i++) v[i] -= ref[i];
        return v;
    };
    std::vector<Trace> tr;
    if (!target.empty()) tr.push_back({s.targetName + " (target)", grid, rel(target), 0x868e96, 2.0, true});
    bool both = comboIndex(s.channel) == 3;
    for (size_t i = 0; i < s.graphs.size(); i++) {
        const auto& g = s.graphs[i];
        if (g.hidden) continue;
        if (both && g.curve.hasL() && g.curve.hasR()) {
            tr.push_back({g.curve.name + " L", grid, rel(processed(s, g, HpChannel::Left)), g.color, 1.4});
            tr.push_back({g.curve.name + " R", grid, rel(processed(s, g, HpChannel::Right)), g.color, 1.4, true});
        } else {
            tr.push_back({g.curve.name, grid, rel(processed(s, g, channelOf(s))), g.color, 1.6});
        }
        if (int(i) == s.eqShown && !g.eq.empty()) {
            auto d = processed(s, g, HpChannel::Average);
            for (size_t k = 0; k < d.size(); k++) d[k] += 20 * std::log10(std::abs(filtersResponse(g.eq, grid[k], g.eqRate)));
            tr.push_back({g.curve.name + " with EQ", grid, rel(d), 0x2f9e44, 2.2});
        }
    }
    double range = std::atof(comboText(s.range).c_str());
    double nd = spinValue(s.normDb);
    s.plot->setX(Scale::Log, 20, 20000, "Hz");
    if (mode == 0)
        s.plot->setY(nd - range * 0.65, nd + range * 0.35, "dB");
    else
        s.plot->setY(-range / 2, range / 2, mode == 1 ? "dB re target" : "dB re baseline");
    if (tr.empty()) s.plot->setMessage("Pick headphones from the list (double-click) or import a measurement.");
    s.plot->setTraces(std::move(tr));
}

void rebuildActive(HpState& s);

void addGraph(HpState& s, HpCurve c) {
    for (const auto& g : s.graphs)
        if (g.curve.name == c.name) return;
    HpGraph g;
    g.color = graphColor(s.graphs.size());
    g.curve = std::move(c);
    s.graphs.push_back(std::move(g));
    rebuildActive(s);
    redraw(s);
}

void rebuildBaselineCombo(HpState& s) {
    s.loading = true;
    int keep = comboIndex(s.baseline);
    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(s.baseline));
    for (const auto& g : s.graphs) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(s.baseline), g.curve.name.c_str());
    gtk_combo_box_set_active(GTK_COMBO_BOX(s.baseline), std::min(std::max(keep, 0), int(s.graphs.size()) - 1));
    s.loading = false;
}

void autoEqGraph(HpState& s, size_t i) {
    if (i >= s.graphs.size()) return;
    auto& g = s.graphs[i];
    std::vector<double> target = s.targetRaw.empty() ? std::vector<double>(hpGrid().size(), 0.0) : processedTarget(s);
    AutoEqSettings e = headphoneEqSettings();
    e.fLow = spinValue(s.eqFrom);
    e.fHigh = spinValue(s.eqTo);
    e.maxFilters = int(spinValue(s.eqFilters));
    e.maxBoostDb = e.maxOverallBoostDb = spinValue(s.eqBoost);
    auto d = smoothDb(channelCurve(g.curve, channelOf(s) == HpChannel::Right ? HpChannel::Right : channelOf(s)), 1.0 / 12.0);
    auto r = headphoneAutoEq(d, target, e);
    g.eq = r.filters;
    g.eqRate = e.sampleRate;
    s.eqShown = int(i);
    double boost = 0;
    for (double f : hpGrid()) boost = std::max(boost, 20 * std::log10(std::abs(filtersResponse(g.eq, f, g.eqRate))));
    EqFormat fmt = eqFormats()[size_t(std::max(0, comboIndex(s.format)))];
    std::string text = exportEq(g.eq, fmt, g.eqRate, g.curve.name + " -> " + (s.targetRaw.empty() ? "flat" : s.targetName), -boost);
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(s.eqText)), text.c_str(), -1);
    setStatus(s, "AutoEQ " + g.curve.name + ": RMS deviation " + fmtNum(r.rmsErrorBefore, 2) + " → " + fmtNum(r.rmsErrorAfter, 2) +
                     " dB with " + std::to_string(g.eq.size()) + " filters, preamp " + fmtNum(-boost, 1) + " dB");
    redraw(s);
}

void rebuildActive(HpState& s) {
    GList* ch = gtk_container_get_children(GTK_CONTAINER(s.active));
    for (GList* c = ch; c; c = c->next) gtk_widget_destroy(GTK_WIDGET(c->data));
    g_list_free(ch);
    for (size_t i = 0; i < s.graphs.size(); i++) {
        auto& g = s.graphs[i];
        GtkWidget* row = hbox(4);
        GdkRGBA rgba;
        char hex[16];
        std::snprintf(hex, sizeof hex, "#%06x", g.color);
        gdk_rgba_parse(&rgba, hex);
        GtkWidget* col = gtk_color_button_new_with_rgba(&rgba);
        gtk_style_context_add_class(gtk_widget_get_style_context(col), "eqm-swatch");
        connect(col, "color-set", [&s, i, col] {
            GdkRGBA c;
            gtk_color_chooser_get_rgba(GTK_COLOR_CHOOSER(col), &c);
            s.graphs[i].color = uint32_t(c.red * 255) << 16 | uint32_t(c.green * 255) << 8 | uint32_t(c.blue * 255);
            redraw(s);
        });
        double imb = channelImbalanceDb(g.curve);
        std::string name = g.curve.name;
        if (imb > 3) name += "  ⚠ L/R " + fmtNum(imb, 1) + " dB";
        GtkWidget* l = label(name);
        gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
        gtk_widget_set_tooltip_text(l, (g.curve.name + "\nChannel imbalance " + fmtNum(imb, 1) + " dB (100 Hz–10 kHz)").c_str());
        GtkWidget* off = spin(-30, 30, 0.5, g.offset, 1);
        gtk_entry_set_width_chars(GTK_ENTRY(off), 4);
        gtk_widget_set_tooltip_text(off, "Level offset (dB)");
        onChanged(off, [&s, i, off] {
            s.graphs[i].offset = spinValue(off);
            redraw(s);
        });
        GtkWidget* hide = check("Hide", g.hidden);
        onToggled(hide, [&s, i, hide] {
            s.graphs[i].hidden = checked(hide);
            redraw(s);
        });
        gtk_box_pack_start(GTK_BOX(row), col, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(row), l, TRUE, TRUE, 0);
        gtk_box_pack_start(GTK_BOX(row), off, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(row), hide, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(row), button("AutoEQ", [&s, i] { autoEqGraph(s, i); }), FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(row), iconButton("list-remove", "Remove", [&s, i] {
                               s.graphs.erase(s.graphs.begin() + long(i));
                               if (s.eqShown == int(i)) s.eqShown = -1;
                               else if (s.eqShown > int(i)) s.eqShown--;
                               // Rebuilding destroys this button; do it from the main loop.
                               g_idle_add([](gpointer d) -> gboolean {
                                   auto* st = static_cast<HpState*>(d);
                                   rebuildActive(*st);
                                   redraw(*st);
                                   return G_SOURCE_REMOVE;
                               }, &s);
                           }),
                           FALSE, FALSE, 0);
        gtk_list_box_insert(GTK_LIST_BOX(s.active), row, -1);
    }
    gtk_widget_show_all(s.active);
    rebuildBaselineCombo(s);
}

void fillTree(HpState& s) {
    gtk_tree_store_clear(s.store);
    auto hits = s.db.search(entryText(s.search));
    std::string brand;
    GtkTreeIter parent;
    size_t shown = 0;
    for (size_t i : hits) {
        const auto& p = s.db.phones()[i];
        if (p.brand != brand || shown == 0) {
            brand = p.brand;
            gtk_tree_store_append(s.store, &parent, nullptr);
            gtk_tree_store_set(s.store, &parent, 0, brand.c_str(), 1, -1, 2, "", -1);
        }
        GtkTreeIter it;
        gtk_tree_store_append(s.store, &it, &parent);
        gtk_tree_store_set(s.store, &it, 0, p.name.c_str(), 1, int(i), 2, p.price.c_str(), -1);
        shown++;
    }
    if (!entryText(s.search).empty()) gtk_tree_view_expand_all(GTK_TREE_VIEW(s.tree));
}

void fillTargets(HpState& s) {
    s.loading = true;
    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(s.target));
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(s.target), "none", "No target");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(s.target), "flat", "Flat");
    for (size_t i = 0; i < s.db.targets().size(); i++) {
        const auto& t = s.db.targets()[i];
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(s.target), ("db:" + std::to_string(i)).c_str(), (t.name + "  [" + t.group + "]").c_str());
    }
    for (size_t i = 0; i < s.fileTargets.size(); i++)
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(s.target), ("file:" + std::to_string(i)).c_str(), s.fileTargets[i].first.c_str());
    gtk_combo_box_set_active(GTK_COMBO_BOX(s.target), 0);
    s.loading = false;
}

void loadDatabase(HpState& s) {
    std::string loc = entryText(s.location);
    s.app->settings.hpLocation = loc;
    setStatus(s, "Loading " + loc + " …");
    struct R {
        bool ok = false;
        HpDatabase db;
        std::string err;
    };
    runAsync<R>(s.loadToken,
                [loc] {
                    R r;
                    r.ok = r.db.load(loc, r.err);
                    return r;
                },
                [&s, loc](R& r) {
                    if (!r.ok) {
                        setStatus(s, "Could not load " + loc + ": " + r.err);
                        return;
                    }
                    s.db = std::move(r.db);
                    fillTree(s);
                    fillTargets(s);
                    setStatus(s, std::to_string(s.db.phones().size()) + " headphones and " + std::to_string(s.db.targets().size()) +
                                     " targets from " + s.db.dataLocation());
                });
}

void addPhone(HpState& s, int index) {
    if (index < 0 || index >= int(s.db.phones().size())) return;
    HpPhone p = s.db.phones()[size_t(index)];
    setStatus(s, "Loading " + p.label() + " …");
    struct R {
        bool ok = false;
        HpCurve c;
        std::string err;
    };
    HpDatabase db = s.db;  // the thread may outlive the window
    auto alive = s.alive;
    runAsync<R>(std::make_shared<int>(0),
                [db, p] {
                    R r;
                    r.ok = db.loadCurve(p, r.c, r.err);
                    return r;
                },
                [&s, p, alive](R& r) {
                    if (!*alive) return;
                    if (!r.ok) return setStatus(s, r.err);
                    setStatus(s, p.label() + (p.price.empty() ? "" : " · " + p.price) + (p.reviewLink.empty() ? "" : " · " + p.reviewLink));
                    addGraph(s, std::move(r.c));
                });
}

void selectTarget(HpState& s) {
    if (s.loading) return;
    std::string id = comboId(s.target);
    s.targetRaw.clear();
    if (id == "flat") {
        s.targetRaw.assign(hpGrid().size(), 0.0);
        s.targetName = "Flat";
    } else if (id.rfind("file:", 0) == 0) {
        size_t i = size_t(std::atoi(id.c_str() + 5));
        if (i < s.fileTargets.size()) {
            s.targetRaw = s.fileTargets[i].second;
            s.targetName = s.fileTargets[i].first;
        }
    } else if (id.rfind("db:", 0) == 0) {
        size_t i = size_t(std::atoi(id.c_str() + 3));
        if (i < s.db.targets().size()) {
            HpTarget t = s.db.targets()[i];
            std::string err;
            std::vector<double> d;
            if (!s.db.loadTarget(t, d, err)) setStatus(s, err);
            s.targetRaw = d;
            s.targetName = t.name;
        }
    }
    redraw(s);
}

}  // namespace

// Exposed for the self test.
void hpLoadLocation(GtkWidget* win, const std::string& location) {
    auto* s = static_cast<HpState*>(g_object_get_data(G_OBJECT(win), "hp-state"));
    if (!s) return;
    gtk_entry_set_text(GTK_ENTRY(s->location), location.c_str());
    loadDatabase(*s);
}

int hpAddFirst(GtkWidget* win, const std::string& query) {
    auto* s = static_cast<HpState*>(g_object_get_data(G_OBJECT(win), "hp-state"));
    if (!s) return -1;
    auto hits = s->db.search(query);
    if (hits.empty()) return -1;
    addPhone(*s, int(hits[0]));
    return int(hits[0]);
}

size_t hpGraphCount(GtkWidget* win) {
    auto* s = static_cast<HpState*>(g_object_get_data(G_OBJECT(win), "hp-state"));
    return s ? s->graphs.size() : 0;
}

size_t hpEqCount(GtkWidget* win, size_t i) {
    auto* s = static_cast<HpState*>(g_object_get_data(G_OBJECT(win), "hp-state"));
    return s && i < s->graphs.size() ? s->graphs[i].eq.size() : 0;
}

void hpSelectTarget(GtkWidget* win, const std::string& id) {
    auto* s = static_cast<HpState*>(g_object_get_data(G_OBJECT(win), "hp-state"));
    if (s) gtk_combo_box_set_active_id(GTK_COMBO_BOX(s->target), id.c_str());
}

void hpAutoEq(GtkWidget* win, size_t i) {
    auto* s = static_cast<HpState*>(g_object_get_data(G_OBJECT(win), "hp-state"));
    if (s) autoEqGraph(*s, i);
}

void hpSetDisplay(GtkWidget* win, int mode) {
    auto* s = static_cast<HpState*>(g_object_get_data(G_OBJECT(win), "hp-state"));
    if (s) gtk_combo_box_set_active(GTK_COMBO_BOX(s->display), mode);
}

void showHeadphones(App& app) {
    if (app.tools.count("headphones")) return (void)gtk_window_present(GTK_WINDOW(app.tools["headphones"]));
    auto* s = new HpState();
    s->app = &app;
    s->win = toolWindow(GTK_WINDOW(app.window), "Headphones", 1300, 820);
    g_object_set_data(G_OBJECT(s->win), "hp-state", s);
    GtkWidget* paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);

    // Left: database browser.
    GtkWidget* left = vbox(6, 8);
    GtkWidget* locRow = hbox(4);
    s->location = entry(app.settings.hpLocation);
    gtk_widget_set_tooltip_text(s->location, "A squig.link site (https://<name>.squig.link/), its data folder, or a local folder with phone_book.json");
    gtk_box_pack_start(GTK_BOX(locRow), s->location, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(locRow), button("_Load", [s] { loadDatabase(*s); }), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(left), heading("Database"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(left), locRow, FALSE, FALSE, 0);
    s->search = gtk_search_entry_new();
    gtk_box_pack_start(GTK_BOX(left), s->search, FALSE, FALSE, 0);
    s->store = gtk_tree_store_new(3, G_TYPE_STRING, G_TYPE_INT, G_TYPE_STRING);
    s->tree = gtk_tree_view_new_with_model(GTK_TREE_MODEL(s->store));
    g_object_unref(s->store);
    gtk_tree_view_set_headers_visible(GTK_TREE_VIEW(s->tree), FALSE);
    GtkCellRenderer* r = gtk_cell_renderer_text_new();
    gtk_tree_view_append_column(GTK_TREE_VIEW(s->tree), gtk_tree_view_column_new_with_attributes("Name", r, "text", 0, nullptr));
    GtkCellRenderer* r2 = gtk_cell_renderer_text_new();
    g_object_set(r2, "xalign", 1.0, nullptr);
    gtk_style_context_add_class(gtk_widget_get_style_context(s->tree), "dim-label");
    gtk_tree_view_append_column(GTK_TREE_VIEW(s->tree), gtk_tree_view_column_new_with_attributes("Price", r2, "text", 2, nullptr));
    gtk_tree_view_set_activate_on_single_click(GTK_TREE_VIEW(s->tree), FALSE);
    g_signal_connect(s->tree, "row-activated", G_CALLBACK(+[](GtkTreeView* tv, GtkTreePath* path, GtkTreeViewColumn*, gpointer d) {
                         auto* st = static_cast<HpState*>(d);
                         GtkTreeIter it;
                         if (!gtk_tree_model_get_iter(gtk_tree_view_get_model(tv), &it, path)) return;
                         int idx = -1;
                         gtk_tree_model_get(gtk_tree_view_get_model(tv), &it, 1, &idx, -1);
                         if (idx < 0)
                             gtk_tree_view_row_expanded(tv, path) ? gtk_tree_view_collapse_row(tv, path)
                                                                  : gtk_tree_view_expand_row(tv, path, FALSE);
                         else
                             addPhone(*st, idx);
                     }),
                     s);
    gtk_box_pack_start(GTK_BOX(left), scrolled(s->tree, 300), TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(left), label("Double-click to add to the graph.", true), FALSE, FALSE, 0);
    GtkWidget* addRow = hbox(4);
    s->measCombo = gtk_combo_box_text_new();
    gtk_box_pack_start(GTK_BOX(addRow), s->measCombo, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(addRow), button("Add", [s] {
                           int i = comboIndex(s->measCombo);
                           if (i < 0 || i >= int(s->app->ms.size())) return;
                           const auto& m = *s->app->ms[size_t(i)];
                           FrOptions o;
                           o.smoothing = {SmoothingType::Fraction, 1.0 / 48.0};
                           o.ppo = 48;
                           o.f1 = 10;
                           auto fr = frequencyResponse(m, o);
                           HpCurve c;
                           c.name = m.name;
                           c.l = resampleTo(fr.f, fr.db, hpGrid());
                           addGraph(*s, std::move(c));
                       }),
                       FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(left), heading("From this session / files"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(left), addRow, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(left), button("_Import measurement (L/R text files)…", [s] {
                           auto files = chooseFiles(GTK_WINDOW(s->win), "Import headphone measurements", {{"Frequency response", {"*.txt", "*.csv", "*.frd"}}},
                                                    s->app->settings.lastDir);
                           // "Name L.txt" + "Name R.txt" become one headphone with two channels.
                           std::map<std::string, HpCurve> byName;
                           for (const auto& f : files) {
                               std::string text, err;
                               std::vector<double> fr, db;
                               if (!readFile(f, text) || !parseFrText(text, fr, db)) continue;
                               std::string n = baseName(f);
                               bool right = n.size() > 2 && (n.substr(n.size() - 2) == " R");
                               bool leftCh = n.size() > 2 && (n.substr(n.size() - 2) == " L");
                               if (right || leftCh) n = n.substr(0, n.size() - 2);
                               auto& c = byName[n];
                               c.name = n;
                               (right ? c.r : c.l) = resampleTo(fr, db, hpGrid());
                           }
                           for (auto& [n, c] : byName) addGraph(*s, c);
                       }),
                       FALSE, FALSE, 0);

    // Right: controls, graph, active list, EQ.
    GtkWidget* right = vbox(6, 8);
    GtkWidget* bar1 = hbox(6);
    s->target = gtk_combo_box_text_new();
    s->tilt = spin(-3, 3, 0.1, 0, 1);
    s->bass = spin(-15, 15, 0.5, 0, 1);
    s->treble = spin(-15, 15, 0.5, 0, 1);
    gtk_box_pack_start(GTK_BOX(bar1), label("Target"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar1), s->target, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar1), button("File…", [s] {
                           std::string p = chooseFile(GTK_WINDOW(s->win), false, "Target curve", {{"Text", {"*.txt", "*.csv"}}}, "",
                                                      s->app->settings.lastDir);
                           if (p.empty()) return;
                           std::vector<double> d;
                           std::string err;
                           if (!loadTargetFile(p, d, err)) return setStatus(*s, err);
                           s->fileTargets.push_back({baseName(p), d});
                           fillTargets(*s);
                           gtk_combo_box_set_active_id(GTK_COMBO_BOX(s->target), ("file:" + std::to_string(s->fileTargets.size() - 1)).c_str());
                       }),
                       FALSE, FALSE, 0);
    for (auto [l, w] : std::vector<std::pair<const char*, GtkWidget*>>{{"Tilt dB/oct", s->tilt}, {"Bass dB", s->bass}, {"Treble dB", s->treble}}) {
        gtk_box_pack_start(GTK_BOX(bar1), label(l), FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(bar1), w, FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(right), bar1, FALSE, FALSE, 0);
    GtkWidget* bar2 = hbox(6);
    s->smoothing = combo({"No smoothing", "1/48 oct", "1/24 oct", "1/12 oct", "1/6 oct", "1/3 oct"}, 2);
    s->normMode = combo({"Normalise at (Hz)", "Normalise level (100 Hz–10 kHz)"}, 0);
    s->normHz = spin(20, 20000, 10, 500, 0);
    s->normDb = spin(0, 140, 1, 60, 0);
    s->display = combo({"Raw", "Compensated (to target)", "Baseline"}, 0);
    s->baseline = gtk_combo_box_text_new();
    s->channel = combo({"L+R average", "Left", "Right", "Both channels"}, 0);
    s->range = combo({"30 dB", "50 dB", "70 dB", "100 dB"}, 1);
    for (GtkWidget* w : {s->smoothing, s->normMode, s->normHz}) gtk_box_pack_start(GTK_BOX(bar2), w, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar2), label("to dB"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar2), s->normDb, FALSE, FALSE, 0);
    for (GtkWidget* w : {s->display, s->baseline, s->channel, s->range}) gtk_box_pack_start(GTK_BOX(bar2), w, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(bar2), button("PNG…", [s] {
                         std::string p = chooseFile(GTK_WINDOW(s->win), true, "Save graph", {{"PNG image", {"*.png"}}}, "headphones.png",
                                                    s->app->settings.lastDir);
                         if (!p.empty() && !s->plot->renderPng(p, 1600, 900)) setStatus(*s, "cannot write " + p);
                     }),
                     FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(right), bar2, FALSE, FALSE, 0);
    s->plot = std::make_unique<Plot>();
    gtk_box_pack_start(GTK_BOX(right), s->plot->widget(), TRUE, TRUE, 0);
    s->status = label("", true);
    gtk_label_set_ellipsize(GTK_LABEL(s->status), PANGO_ELLIPSIZE_END);
    gtk_box_pack_start(GTK_BOX(right), s->status, FALSE, FALSE, 0);

    GtkWidget* lower = hbox(10);
    s->active = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(s->active), GTK_SELECTION_NONE);
    GtkWidget* activeBox = vbox(4);
    gtk_box_pack_start(GTK_BOX(activeBox), heading("On the graph"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(activeBox), scrolled(s->active, 150), TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(lower), activeBox, TRUE, TRUE, 0);
    GtkWidget* eqBox = vbox(4);
    gtk_box_pack_start(GTK_BOX(eqBox), heading("AutoEQ to the target"), FALSE, FALSE, 0);
    GtkWidget* eqRow = hbox(4);
    s->eqFrom = spin(20, 20000, 10, 20, 0);
    s->eqTo = spin(100, 20000, 100, 12000, 0);
    s->eqFilters = spin(1, 20, 1, 8, 0);
    s->eqBoost = spin(0, 15, 0.5, 6, 1);
    for (auto [l, w] : std::vector<std::pair<const char*, GtkWidget*>>{{"Hz", s->eqFrom}, {"to", s->eqTo}, {"Filters", s->eqFilters}, {"Max boost", s->eqBoost}}) {
        gtk_box_pack_start(GTK_BOX(eqRow), label(l), FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(eqRow), w, FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(eqBox), eqRow, FALSE, FALSE, 0);
    s->eqText = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(s->eqText), FALSE);
    gtk_style_context_add_class(gtk_widget_get_style_context(s->eqText), "eqm-mono");
    gtk_box_pack_start(GTK_BOX(eqBox), scrolled(s->eqText, 110), TRUE, TRUE, 0);
    GtkWidget* exRow = hbox(4);
    std::vector<std::string> fmts;
    for (EqFormat f : eqFormats()) fmts.push_back(eqFormatDescription(f));
    s->format = combo(fmts, 1);
    gtk_box_pack_start(GTK_BOX(exRow), s->format, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(exRow), button("_Save…", [s] {
                           if (s->eqShown < 0 || s->eqShown >= int(s->graphs.size())) return setStatus(*s, "Run AutoEQ on a headphone first.");
                           const auto& g = s->graphs[size_t(s->eqShown)];
                           EqFormat fmt = eqFormats()[size_t(std::max(0, comboIndex(s->format)))];
                           double boost = 0;
                           for (double f : hpGrid()) boost = std::max(boost, 20 * std::log10(std::abs(filtersResponse(g.eq, f, g.eqRate))));
                           std::string p = chooseFile(GTK_WINDOW(s->win), true, "Save EQ", {{eqFormatDescription(fmt), {std::string("*") + eqFormatExtension(fmt)}}},
                                                      g.curve.name + " EQ" + eqFormatExtension(fmt), s->app->settings.lastDir);
                           if (p.empty()) return;
                           if (!writeFile(p, exportEq(g.eq, fmt, g.eqRate, g.curve.name + " -> " + s->targetName, -boost)))
                               setStatus(*s, "cannot write " + p);
                           else
                               setStatus(*s, "Saved " + p);
                       }),
                       FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(exRow), button("To _session", [s] {
                           // The headphone as a measurement in the main window (with its EQ), e.g. for the EQ window.
                           if (s->graphs.empty()) return;
                           size_t i = s->eqShown >= 0 ? size_t(s->eqShown) : 0;
                           const auto& g = s->graphs[i];
                           Measurement m;
                           m.name = g.curve.name;
                           m.date = nowIso();
                           m.frFreq = hpGrid();
                           m.frDb = processed(*s, g, HpChannel::Average);
                           m.eq = g.eq;
                           m.eqSampleRate = g.eqRate;
                           m.notes = "Headphone response from " + s->db.dataLocation();
                           s->app->add(std::move(m), false);
                           setStatus(*s, "Added " + g.curve.name + " to the session.");
                       }),
                       FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(eqBox), exRow, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(lower), eqBox, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(right), lower, FALSE, FALSE, 0);

    gtk_paned_pack1(GTK_PANED(paned), left, FALSE, FALSE);
    gtk_paned_pack2(GTK_PANED(paned), right, TRUE, FALSE);
    gtk_paned_set_position(GTK_PANED(paned), 330);
    gtk_container_add(GTK_CONTAINER(s->win), paned);

    connect(s->search, "search-changed", [s] { fillTree(*s); });
    onChanged(s->target, [s] { selectTarget(*s); });
    for (GtkWidget* w : {s->tilt, s->bass, s->treble, s->smoothing, s->normMode, s->normHz, s->normDb, s->display, s->baseline,
                         s->channel, s->range})
        onChanged(w, [s] { redraw(*s); });
    auto fillMeas = [s] {
        gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(s->measCombo));
        for (size_t i = 0; i < s->app->ms.size(); i++)
            gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(s->measCombo), (std::to_string(i + 1) + ": " + s->app->ms[i]->name).c_str());
        gtk_combo_box_set_active(GTK_COMBO_BOX(s->measCombo), std::max(0, s->app->selected));
    };
    fillMeas();
    s->listener = app.listen(fillMeas);
    fillTargets(*s);
    redraw(*s);
    registerTool(app, "headphones", s->win, [s, &app] {
        app.unlisten(s->listener);
        *s->token = *s->loadToken = -1000000;
        *s->alive = false;
        saveSettings(app.settings);
        delete s;
    });
    // Load the database right away unless this is a test run (no network there).
    extern bool gOffscreen;
    if (!gOffscreen && !app.settings.hpLocation.empty()) loadDatabase(*s);
}

}  // namespace eqmgui
