// EQ window: target curve, automatic parametric EQ, editable filter table, predicted response and
// export to EQ software.
#include <algorithm>
#include <cmath>

#include "analysis.hpp"
#include "app.hpp"
#include "autoeq.hpp"
#include "io.hpp"
#include "plot.hpp"
#include "textutil.hpp"
#include "widgets.hpp"

using namespace eqm;

namespace eqmgui {

namespace {

enum Col { C_NUM, C_ON, C_TYPE, C_FC, C_GAIN, C_Q, C_N };

struct EqState {
    App* app;
    GtkWidget *win, *meas, *level, *autoLevel, *bass, *bassHz, *tilt, *lf, *hf, *houseLabel, *from, *to, *maxFilters,
        *maxBoost, *maxOverall, *flatness, *shelves, *rate, *smoothing, *format, *info, *tree;
    GtkListStore* store;
    std::vector<std::pair<double, double>> house;
    std::string housePath;
    std::unique_ptr<Plot> plot;
    std::shared_ptr<int> token = std::make_shared<int>(0), matchToken = std::make_shared<int>(0);
    int listener = 0;
    int index = -1;  // measurement being equalised
    bool loading = false;
};

TargetSettings target(EqState& s) {
    TargetSettings t;
    t.autoLevel = checked(s.autoLevel);
    t.levelDb = spinValue(s.level);
    t.bassBoostDb = spinValue(s.bass);
    t.bassBoostHz = spinValue(s.bassHz);
    t.tiltDbPerOct = spinValue(s.tilt);
    t.lfCutoffHz = spinValue(s.lf);
    t.hfCutoffHz = spinValue(s.hf);
    t.houseCurve = s.house;
    return t;
}

AutoEqSettings eqSettings(EqState& s) {
    AutoEqSettings e;
    e.fLow = spinValue(s.from);
    e.fHigh = spinValue(s.to);
    e.maxFilters = int(spinValue(s.maxFilters));
    e.maxBoostDb = spinValue(s.maxBoost);
    e.maxOverallBoostDb = spinValue(s.maxOverall);
    e.flatnessDb = spinValue(s.flatness);
    e.allowShelves = checked(s.shelves);
    e.sampleRate = std::atof(comboText(s.rate).c_str());
    parseSmoothing(comboId(s.smoothing), e.smoothing);
    return e;
}

MeasPtr measurement(EqState& s) {
    return s.index >= 0 && s.index < int(s.app->ms.size()) ? s.app->ms[size_t(s.index)] : nullptr;
}

void fillTable(EqState& s) {
    s.loading = true;
    gtk_list_store_clear(s.store);
    auto m = measurement(s);
    if (m)
        for (size_t i = 0; i < m->eq.size(); i++) {
            const auto& f = m->eq[i];
            GtkTreeIter it;
            gtk_list_store_append(s.store, &it);
            gtk_list_store_set(s.store, &it, C_NUM, int(i + 1), C_ON, f.enabled, C_TYPE, filterTypeName(f.type), C_FC,
                               fmtNum(f.fc, 1).c_str(), C_GAIN, filterTypeHasGain(f.type) ? fmtNum(f.gainDb, 2).c_str() : "",
                               C_Q, filterTypeHasQ(f.type) ? fmtNum(f.q, 3).c_str() : "", -1);
        }
    s.loading = false;
}

void redraw(EqState& s) {
    auto m = measurement(s);
    if (!m) {
        s.plot->clear();
        s.plot->setMessage("Select a measurement to equalise.");
        return;
    }
    TargetSettings t = target(s);
    AutoEqSettings e = eqSettings(s);
    struct R {
        FreqResponse raw, eqd;
        double level = 0;
    };
    double lo = e.fLow, hi = e.fHigh;
    runAsync<R>(
        s.token,
        [m, t, e] {
            R r;
            FrOptions o;
            o.smoothing = e.smoothing;
            o.ppo = 48;
            o.f1 = 10;
            r.raw = frequencyResponse(*m, o);
            o.applyEq = true;
            r.eqd = frequencyResponse(*m, o);
            if (t.autoLevel) {
                double acc = 0;
                int n = 0;
                for (size_t i = 0; i < r.raw.f.size(); i++)
                    if (r.raw.f[i] >= e.fLow && r.raw.f[i] <= e.fHigh) acc += r.raw.db[i] - targetShapeDb(t, r.raw.f[i]), n++;
                r.level = n ? acc / n : 0;
            } else {
                r.level = t.levelDb;
            }
            return r;
        },
        [&s, m, t, lo, hi](R& r) {
            std::vector<double> tgt(r.raw.f.size()), filt(r.raw.f.size());
            for (size_t i = 0; i < tgt.size(); i++) {
                tgt[i] = r.level + targetShapeDb(t, r.raw.f[i]);
                filt[i] = r.level + 20 * std::log10(std::abs(filtersResponse(m->eq, r.raw.f[i], m->eqSampleRate)));
            }
            std::vector<Trace> tr;
            tr.push_back({m->name, r.raw.f, r.raw.db, m->color, 1.4});
            tr.push_back({"Target", r.raw.f, tgt, 0x868e96, 2.0, true});
            if (!m->eq.empty()) {
                tr.push_back({"Filters (offset to target)", r.raw.f, filt, 0x7048e8, 1.2});
                tr.push_back({"Predicted with EQ", r.eqd.f, r.eqd.db, 0x2f9e44, 1.8});
            }
            double mx = -1e300;
            for (size_t i = 0; i < r.raw.f.size(); i++)
                if (r.raw.f[i] > 15) mx = std::max(mx, r.raw.db[i]);
            double top = std::ceil((mx + 6) / 5) * 5;
            s.plot->setX(Scale::Log, 15, std::min(20000.0, m->sampleRate / 2), "Hz");
            s.plot->setY(top - 50, top, m->splCalibrated ? "dB SPL" : "dB");
            s.plot->setRegions({{lo, hi, 0x2f9e44, 0.07}});
            s.plot->setTraces(std::move(tr));
            if (!s.loading) {
                s.loading = true;
                setSpin(s.level, r.level);
                s.loading = false;
            }
            // Error in the match range.
            double e0 = 0, e1 = 0;
            int n = 0;
            for (size_t i = 0; i < r.raw.f.size(); i++)
                if (r.raw.f[i] >= lo && r.raw.f[i] <= hi) {
                    e0 += std::pow(r.raw.db[i] - tgt[i], 2);
                    e1 += std::pow(r.eqd.db[i] - tgt[i], 2);
                    n++;
                }
            std::string inf = n ? "RMS deviation from target " + formatFreq(lo) + "–" + formatFreq(hi) + " Hz: " +
                                      fmtNum(std::sqrt(e0 / n), 2) + " dB without EQ, " + fmtNum(std::sqrt(e1 / n), 2) + " dB with EQ (" +
                                      std::to_string(m->eq.size()) + " filters)"
                                : "";
            gtk_label_set_text(GTK_LABEL(s.info), inf.c_str());
        });
}

void setFilters(EqState& s, std::vector<FilterSpec> f, double rate) {
    if (s.index < 0) return;
    s.app->modify(s.index, [&](Measurement& m) {
        m.eq = std::move(f);
        m.eqSampleRate = rate;
    });
    fillTable(s);
    s.app->changed(true);
}

void autoMatch(EqState& s) {
    auto m = measurement(s);
    if (!m) return;
    AutoEqSettings e = eqSettings(s);
    TargetSettings t = target(s);
    gtk_label_set_text(GTK_LABEL(s.info), "Matching…");
    runAsync<AutoEqResult>(s.matchToken, [m, t, e] { return autoEq(*m, t, e); },
                           [&s, e](AutoEqResult& r) {
                               setFilters(s, r.filters, e.sampleRate);
                               s.app->setStatus("Auto EQ: " + std::to_string(r.filters.size()) + " filters, RMS error " +
                                                fmtNum(r.rmsErrorBefore, 2) + " → " + fmtNum(r.rmsErrorAfter, 2) + " dB");
                           });
}

void optimise(EqState& s) {
    auto m = measurement(s);
    if (!m || m->eq.empty()) return;
    AutoEqSettings e = eqSettings(s);
    TargetSettings t = target(s);
    FrOptions o;
    o.smoothing = e.smoothing;
    o.f1 = e.fLow;
    o.f2 = e.fHigh;
    o.ppo = e.ppo;
    auto r = frequencyResponse(*m, o);
    auto res = autoEq(r.f, r.db, t, AutoEqSettings{e.fLow, e.fHigh, 0});  // target on the grid only
    auto filters = m->eq;
    e.sampleRate = m->eqSampleRate;
    optimiseFilters(filters, res.f, res.measuredDb, res.targetDb, e);
    setFilters(s, filters, m->eqSampleRate);
}

void exportFilters(EqState& s) {
    auto m = measurement(s);
    if (!m) return;
    EqFormat fmt = eqFormats()[size_t(std::max(0, comboIndex(s.format)))];
    // Pre-amplification so the EQ never boosts above 0 dB.
    double boost = 0;
    for (double f : logGrid(10, 20000, 24)) boost = std::max(boost, 20 * std::log10(std::abs(filtersResponse(m->eq, f, m->eqSampleRate))));
    std::string text = exportEq(m->eq, fmt, m->eqSampleRate, m->name, -boost);
    std::string path = chooseFile(GTK_WINDOW(s.win), true, "Export EQ filters", {{eqFormatDescription(fmt), {std::string("*") + eqFormatExtension(fmt)}}},
                                  m->name + " EQ" + eqFormatExtension(fmt), s.app->settings.lastDir);
    if (path.empty()) return;
    if (!writeFile(path, text)) return errorDialog(GTK_WINDOW(s.win), "cannot write " + path);
    s.app->setStatus("Exported " + std::string(eqFormatDescription(fmt)) + " to " + path);
}

void importFilters(EqState& s) {
    std::string path = chooseFile(GTK_WINDOW(s.win), false, "Import EQ filters", {{"Filter text", {"*.txt"}}}, "", s.app->settings.lastDir);
    if (path.empty()) return;
    std::string text, err;
    std::vector<FilterSpec> f;
    if (!readFile(path, text) || !importEq(text, f, nullptr, err)) return errorDialog(GTK_WINDOW(s.win), err.empty() ? "cannot read " + path : err);
    setFilters(s, f, std::atof(comboText(s.rate).c_str()));
}

void cellEdited(EqState& s, const gchar* pathStr, const gchar* text, int col) {
    auto m = measurement(s);
    if (!m) return;
    int row = std::atoi(pathStr);
    if (row < 0 || row >= int(m->eq.size())) return;
    auto f = m->eq;
    FilterSpec& x = f[size_t(row)];
    double v = std::atof(text);
    switch (col) {
        case C_TYPE: filterTypeFromName(text, x.type); break;
        case C_FC: if (v > 0) x.fc = v; break;
        case C_GAIN: x.gainDb = std::min(std::max(v, -40.0), 30.0); break;
        case C_Q: if (v > 0) x.q = v; break;
    }
    setFilters(s, f, m->eqSampleRate);
}

GtkWidget* buildTable(EqState& s) {
    s.store = gtk_list_store_new(C_N, G_TYPE_INT, G_TYPE_BOOLEAN, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING);
    s.tree = gtk_tree_view_new_with_model(GTK_TREE_MODEL(s.store));
    g_object_unref(s.store);
    auto text = [&](const char* title, int col, bool editable) {
        GtkCellRenderer* r = gtk_cell_renderer_text_new();
        g_object_set(r, "editable", editable, "xalign", 1.0, nullptr);
        g_object_set_data(G_OBJECT(r), "col", GINT_TO_POINTER(col));
        g_signal_connect(r, "edited", G_CALLBACK(+[](GtkCellRendererText* r, gchar* path, gchar* t, gpointer d) {
                             cellEdited(*static_cast<EqState*>(d), path, t, GPOINTER_TO_INT(g_object_get_data(G_OBJECT(r), "col")));
                         }),
                         &s);
        GtkTreeViewColumn* c = gtk_tree_view_column_new_with_attributes(title, r, "text", col, nullptr);
        gtk_tree_view_column_set_expand(c, TRUE);
        gtk_tree_view_append_column(GTK_TREE_VIEW(s.tree), c);
    };
    text("#", C_NUM, false);
    GtkCellRenderer* tog = gtk_cell_renderer_toggle_new();
    g_signal_connect(tog, "toggled", G_CALLBACK(+[](GtkCellRendererToggle*, gchar* path, gpointer d) {
                         auto& s = *static_cast<EqState*>(d);
                         auto m = measurement(s);
                         int row = std::atoi(path);
                         if (!m || row < 0 || row >= int(m->eq.size())) return;
                         auto f = m->eq;
                         f[size_t(row)].enabled = !f[size_t(row)].enabled;
                         setFilters(s, f, m->eqSampleRate);
                     }),
                     &s);
    gtk_tree_view_append_column(GTK_TREE_VIEW(s.tree), gtk_tree_view_column_new_with_attributes("On", tog, "active", C_ON, nullptr));
    // Type as a combo cell.
    GtkListStore* types = gtk_list_store_new(1, G_TYPE_STRING);
    for (FilterType t : {FilterType::PK, FilterType::LS, FilterType::HS, FilterType::LP, FilterType::HP, FilterType::LP1,
                         FilterType::HP1, FilterType::BP, FilterType::Notch, FilterType::AP}) {
        GtkTreeIter it;
        gtk_list_store_append(types, &it);
        gtk_list_store_set(types, &it, 0, filterTypeName(t), -1);
    }
    GtkCellRenderer* cr = gtk_cell_renderer_combo_new();
    g_object_set(cr, "model", types, "text-column", 0, "editable", TRUE, "has-entry", FALSE, nullptr);
    g_object_unref(types);
    g_object_set_data(G_OBJECT(cr), "col", GINT_TO_POINTER(C_TYPE));
    g_signal_connect(cr, "edited", G_CALLBACK(+[](GtkCellRendererText*, gchar* path, gchar* t, gpointer d) {
                         cellEdited(*static_cast<EqState*>(d), path, t, C_TYPE);
                     }),
                     &s);
    gtk_tree_view_append_column(GTK_TREE_VIEW(s.tree), gtk_tree_view_column_new_with_attributes("Type", cr, "text", C_TYPE, nullptr));
    text("Fc (Hz)", C_FC, true);
    text("Gain (dB)", C_GAIN, true);
    text("Q", C_Q, true);
    return scrolled(s.tree, 180);
}

void followSelection(EqState& s) {
    s.loading = true;
    std::vector<std::pair<std::string, std::string>> items;
    for (size_t i = 0; i < s.app->ms.size(); i++) items.push_back({std::to_string(i), std::to_string(i + 1) + ": " + s.app->ms[i]->name});
    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(s.meas));
    for (const auto& [id, l] : items) gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(s.meas), id.c_str(), l.c_str());
    s.index = s.app->selected;
    gtk_combo_box_set_active(GTK_COMBO_BOX(s.meas), s.index);
    s.loading = false;
    fillTable(s);
    redraw(s);
}

}  // namespace

void showEqWindow(App& app) {
    if (app.tools.count("eq")) return (void)gtk_window_present(GTK_WINDOW(app.tools["eq"]));
    auto* s = new EqState();
    s->app = &app;
    s->win = toolWindow(GTK_WINDOW(app.window), "EQ", 1180, 760);
    GtkWidget* paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    GtkWidget* left = vbox(6, 8);

    GtkWidget* g = grid();
    s->meas = gtk_combo_box_text_new();
    gridRow(g, 0, "Measurement", s->meas);
    gtk_box_pack_start(GTK_BOX(left), g, FALSE, FALSE, 0);

    GtkWidget* tg = grid();
    s->autoLevel = check("Automatic", true);
    s->level = spin(-200, 200, 0.5, 75, 1);
    s->bass = spin(-20, 20, 0.5, 0, 1);
    s->bassHz = spin(20, 500, 5, 100, 0);
    s->tilt = spin(-3, 3, 0.1, 0, 2);
    s->lf = spin(0, 500, 1, 0, 0);
    s->hf = spin(0, 30000, 100, 0, 0);
    s->houseLabel = label("No house curve", true);
    gridRow(tg, 0, "Target level (dB)", s->level, s->autoLevel);
    gridRow(tg, 1, "Bass boost (dB)", s->bass);
    gridRow(tg, 2, "Bass boost corner (Hz)", s->bassHz);
    gridRow(tg, 3, "Tilt (dB/octave)", s->tilt);
    gridRow(tg, 4, "LF roll-off (Hz, 0 = off)", s->lf);
    gridRow(tg, 5, "HF roll-off (Hz, 0 = off)", s->hf);
    GtkWidget* hrow = hbox(4);
    gtk_box_pack_start(GTK_BOX(hrow), s->houseLabel, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(hrow), button("Load…", [s] {
                           std::string p = chooseFile(GTK_WINDOW(s->win), false, "House curve", {{"Text", {"*.txt", "*.csv"}}}, "",
                                                      s->app->settings.lastDir);
                           if (p.empty()) return;
                           std::string err;
                           if (!loadHouseCurve(p, s->house, err)) return errorDialog(GTK_WINDOW(s->win), err);
                           gtk_label_set_text(GTK_LABEL(s->houseLabel), baseName(p).c_str());
                           redraw(*s);
                       }),
                       FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hrow), button("Clear", [s] {
                           s->house.clear();
                           gtk_label_set_text(GTK_LABEL(s->houseLabel), "No house curve");
                           redraw(*s);
                       }),
                       FALSE, FALSE, 0);
    gridRow(tg, 6, "House curve", hrow);
    gtk_box_pack_start(GTK_BOX(left), frame("Target", tg), FALSE, FALSE, 0);

    GtkWidget* mg = grid();
    s->from = spin(5, 20000, 1, 20, 0);
    s->to = spin(20, 24000, 10, 200, 0);
    s->maxFilters = spin(1, 40, 1, 10, 0);
    s->maxBoost = spin(0, 20, 0.5, 3, 1);
    s->maxOverall = spin(0, 20, 0.5, 0, 1);
    s->flatness = spin(0.1, 6, 0.1, 1, 1);
    s->shelves = check("Allow shelf filters", false);
    s->rate = combo({"44100", "48000", "88200", "96000", "192000"}, 1);
    std::vector<std::pair<std::string, std::string>> sms;
    for (const auto& c : smoothingChoices()) sms.push_back({c, c == "var" ? "Variable (recommended)" : c});
    s->smoothing = comboIds(sms, "var");
    gridRow(mg, 0, "Match from (Hz)", s->from);
    gridRow(mg, 1, "Match to (Hz)", s->to);
    gridRow(mg, 2, "Maximum filters", s->maxFilters);
    gridRow(mg, 3, "Max boost / filter (dB)", s->maxBoost);
    gridRow(mg, 4, "Max overall boost (dB)", s->maxOverall);
    gridRow(mg, 5, "Flatness target (± dB)", s->flatness);
    gridRow(mg, 6, "Smoothing", s->smoothing);
    gridRow(mg, 7, "Filter sample rate", s->rate);
    gtk_grid_attach(GTK_GRID(mg), s->shelves, 0, 8, 3, 1);
    gtk_box_pack_start(GTK_BOX(left), frame("Matching", mg), FALSE, FALSE, 0);

    GtkWidget* actions = hbox(4);
    GtkWidget* match = button("_Match response to target", [s] { autoMatch(*s); });
    gtk_style_context_add_class(gtk_widget_get_style_context(match), "suggested-action");
    gtk_box_pack_start(GTK_BOX(actions), match, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(actions), button("_Optimise", [s] { optimise(*s); }), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(left), actions, FALSE, FALSE, 0);

    GtkWidget* tbtn = hbox(4);
    gtk_box_pack_start(GTK_BOX(tbtn), button("_Add filter", [s] {
                           auto m = measurement(*s);
                           if (!m) return;
                           auto f = m->eq;
                           f.push_back({FilterType::PK, true, 100, 0, 2});
                           setFilters(*s, f, m->eqSampleRate);
                       }),
                       FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(tbtn), button("_Remove filter", [s] {
                           auto m = measurement(*s);
                           GtkTreeIter it;
                           GtkTreeModel* model;
                           if (!m || !gtk_tree_selection_get_selected(gtk_tree_view_get_selection(GTK_TREE_VIEW(s->tree)), &model, &it)) return;
                           int num = 0;
                           gtk_tree_model_get(model, &it, C_NUM, &num, -1);
                           auto f = m->eq;
                           if (num >= 1 && num <= int(f.size())) f.erase(f.begin() + (num - 1));
                           setFilters(*s, f, m->eqSampleRate);
                       }),
                       FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(tbtn), button("C_lear filters", [s] {
                           if (auto m = measurement(*s)) setFilters(*s, {}, m->eqSampleRate);
                       }),
                       FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(left), tbtn, FALSE, FALSE, 0);

    GtkWidget* right = vbox(6, 8);
    s->plot = std::make_unique<Plot>();
    gtk_box_pack_start(GTK_BOX(right), s->plot->widget(), TRUE, TRUE, 0);
    s->info = label("", true);
    gtk_box_pack_start(GTK_BOX(right), s->info, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(right), buildTable(*s), FALSE, FALSE, 0);
    GtkWidget* ex = hbox(6);
    std::vector<std::string> fmts;
    for (EqFormat f : eqFormats()) fmts.push_back(eqFormatDescription(f));
    s->format = combo(fmts, 1);
    gtk_box_pack_start(GTK_BOX(ex), label("Export as"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(ex), s->format, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(ex), button("_Export…", [s] { exportFilters(*s); }), FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(ex), button("_Import…", [s] { importFilters(*s); }), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(right), ex, FALSE, FALSE, 0);

    gtk_paned_pack1(GTK_PANED(paned), scrolled(left), FALSE, FALSE);
    gtk_paned_pack2(GTK_PANED(paned), right, TRUE, FALSE);
    gtk_paned_set_position(GTK_PANED(paned), 470);
    gtk_widget_set_size_request(left, 450, -1);
    gtk_container_add(GTK_CONTAINER(s->win), paned);

    for (GtkWidget* w : {s->level, s->bass, s->bassHz, s->tilt, s->lf, s->hf, s->from, s->to, s->smoothing})
        onChanged(w, [s] {
            if (!s->loading) redraw(*s);
        });
    onToggled(s->autoLevel, [s] {
        gtk_widget_set_sensitive(s->level, !checked(s->autoLevel));
        redraw(*s);
    });
    gtk_widget_set_sensitive(s->level, FALSE);
    onChanged(s->meas, [s] {
        if (s->loading) return;
        std::string id = comboId(s->meas);
        if (!id.empty()) s->app->select(std::atoi(id.c_str()));
    });
    s->listener = app.listen([s] { followSelection(*s); });
    followSelection(*s);
    registerTool(app, "eq", s->win, [s, &app] {
        app.unlisten(s->listener);
        // Drop results of computations still running.
        *s->token = -1000000;
        *s->matchToken = -1000000;
        delete s;
    });
}

}  // namespace eqmgui
