// Graph views of the main window: SPL & phase, all SPL, distortion, impulse, step, group delay,
// RT60, spectrogram and waterfall. Heavy computations run on worker threads (runAsync).
#include <algorithm>
#include <cmath>
#include <memory>

#include "analysis.hpp"
#include "app.hpp"
#include "decay.hpp"
#include "distortion.hpp"
#include "plot.hpp"
#include "signal.hpp"
#include "widgets.hpp"

using namespace eqm;

namespace eqmgui {

namespace {

const uint32_t kHarmonicColors[] = {0xe8590c, 0x2f9e44, 0x7048e8, 0xd6336c, 0x0c8599, 0xf59f00, 0x5c940d, 0xae3ec9};
const uint32_t kGrey = 0x868e96;

struct ViewCtx {
    App* app;
    std::shared_ptr<Plot> plot = std::make_shared<Plot>();
    std::shared_ptr<int> token = std::make_shared<int>(0);
    GtkWidget* box = nullptr;
    GtkWidget* bar = nullptr;
};

std::shared_ptr<ViewCtx> makeCtx(App& app) {
    auto c = std::make_shared<ViewCtx>();
    c->app = &app;
    c->box = vbox(0);
    // Wraps onto more lines when the window is narrow (tiled).
    c->bar = gtk_flow_box_new();
    gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(c->bar), GTK_SELECTION_NONE);
    gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(c->bar), 30);
    gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(c->bar), 8);
    gtk_container_set_border_width(GTK_CONTAINER(c->bar), 4);
    gtk_box_pack_start(GTK_BOX(c->box), c->bar, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(c->box), c->plot->widget(), TRUE, TRUE, 0);
    return c;
}

void addToBar(ViewCtx& c, const std::string& text, GtkWidget* w) {
    GtkWidget* item = hbox(4);
    if (!text.empty()) gtk_box_pack_start(GTK_BOX(item), label(text), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(item), w, FALSE, FALSE, 0);
    gtk_flow_box_insert(GTK_FLOW_BOX(c.bar), item, -1);
    // Flow box children take focus and highlight on hover; the controls inside should.
    gtk_widget_set_can_focus(gtk_widget_get_parent(item), FALSE);
}

GtkWidget* smoothingCombo(const Smoothing& current) {
    std::vector<std::pair<std::string, std::string>> items;
    for (const auto& s : smoothingChoices()) {
        std::string lbl = s == "none" ? "No smoothing" : s == "psy" ? "Psychoacoustic" : s == "var" ? "Variable" : s == "erb" ? "ERB" : s + " octave";
        items.push_back({s, lbl});
    }
    return comboIds(items, smoothingName(current));
}

Smoothing smoothingOf(GtkWidget* combo) {
    Smoothing s;
    parseSmoothing(comboId(combo), s);
    return s;
}

double maxIn(const std::vector<double>& f, const std::vector<double>& y, double f1, double f2) {
    double m = -1e300;
    for (size_t i = 0; i < f.size() && i < y.size(); i++)
        if (f[i] >= f1 && f[i] <= f2 && std::isfinite(y[i])) m = std::max(m, y[i]);
    return m;
}

double topOf(double mx) { return std::ceil((mx + 4) / 5.0) * 5.0; }

double homeHz(const MeasPtr& m) { return std::min(20000.0, m ? m->sampleRate / 2 : 20000.0); }

void noData(ViewCtx& c, const std::string& msg) {
    c.plot->clear();
    c.plot->setMessage(msg);
}

const char* kNoMeas = "No measurement selected. Measure (Ctrl+M) or open/import one (Ctrl+O).";

std::string unitOf(const MeasPtr& m) { return m && m->splCalibrated ? "dB SPL" : "dB"; }

// ---------------------------------------------------------------- SPL & phase
View splView(App& app) {
    auto c = makeCtx(app);
    GtkWidget* sm = smoothingCombo(app.settings.smoothing);
    GtkWidget* phase = check("Phase", false);
    GtkWidget* minph = check("Min phase", false);
    GtkWidget* excess = check("Excess phase", false);
    GtkWidget* eq = check("With EQ", true);
    GtkWidget* range = spin(10, 150, 5, 60, 0);
    addToBar(*c, "", sm);
    addToBar(*c, "", phase);
    addToBar(*c, "", minph);
    addToBar(*c, "", excess);
    addToBar(*c, "", eq);
    addToBar(*c, "Range", range);
    addToBar(*c, "", button("_Windows…", [&app] { showWindowsDialog(app); }));
    View v{"spl", "SPL & Phase", c->box, nullptr, nullptr, nullptr};
    v.update = [c, sm, phase, minph, excess, eq, range] {
        App& app = *c->app;
        auto m = app.current();
        if (!m) return noData(*c, kNoMeas);
        FrOptions o;
        o.smoothing = smoothingOf(sm);
        o.minPhase = checked(minph) || checked(excess);
        bool withEq = checked(eq) && !m->eq.empty();
        bool ph = checked(phase), mp = checked(minph), ex = checked(excess);
        double rng = spinValue(range);
        struct R {
            FreqResponse raw, eq;
        };
        runAsync<R>(
            c->token,
            [m, o, withEq] {
                R r;
                r.raw = frequencyResponse(*m, o);
                if (withEq) {
                    FrOptions oe = o;
                    oe.applyEq = true;
                    oe.minPhase = false;
                    r.eq = frequencyResponse(*m, oe);
                }
                return r;
            },
            [c, m, ph, mp, ex, rng, withEq](R& r) {
                std::vector<Trace> t;
                t.push_back({m->name, r.raw.f, r.raw.db, m->color, 1.6});
                if (withEq) t.push_back({m->name + " with EQ", r.eq.f, r.eq.db, 0x2f9e44, 1.6});
                if (ph) t.push_back({"Phase", r.raw.f, r.raw.phaseDeg, m->color, 1.0, true, true, TraceStyle::Line, 0.7});
                if (mp && !r.raw.minPhaseDeg.empty())
                    t.push_back({"Minimum phase", r.raw.f, r.raw.minPhaseDeg, 0x7048e8, 1.0, true, true});
                if (ex && !r.raw.excessPhaseDeg.empty())
                    t.push_back({"Excess phase", r.raw.f, r.raw.excessPhaseDeg, 0xd6336c, 1.0, true, true});
                double hi = homeHz(m);
                double top = topOf(std::max(maxIn(r.raw.f, r.raw.db, 15, hi), withEq ? maxIn(r.eq.f, r.eq.db, 15, hi) : -1e300));
                c->plot->setX(Scale::Log, 15, hi, "Hz");
                c->plot->setY(top - rng, top, unitOf(m));
                c->plot->setY2(ph || mp || ex, -180, 180, "deg");
                c->plot->setTraces(std::move(t));
            });
    };
    for (GtkWidget* w : {sm, range}) onChanged(w, v.update);
    for (GtkWidget* w : {phase, minph, excess, eq}) onToggled(w, v.update);
    v.png = [c](const std::string& p) { return c->plot->renderPng(p, 1400, 800); };
    v.hasData = [c] { return c->plot->hasData(); };
    return v;
}

// ---------------------------------------------------------------- All SPL
View allSplView(App& app) {
    auto c = makeCtx(app);
    GtkWidget* sm = smoothingCombo({SmoothingType::Fraction, 1.0 / 6.0});
    GtkWidget* eq = check("With EQ", false);
    GtkWidget* range = spin(10, 150, 5, 60, 0);
    GtkWidget* norm = check("Align levels at", false);
    GtkWidget* normHz = spin(20, 20000, 10, 1000, 0);
    addToBar(*c, "", sm);
    addToBar(*c, "", eq);
    addToBar(*c, "", norm);
    addToBar(*c, "", normHz);
    addToBar(*c, "Hz   Range", range);
    View v{"all-spl", "All SPL", c->box, nullptr, nullptr, nullptr};
    v.update = [c, sm, eq, range, norm, normHz] {
        App& app = *c->app;
        std::vector<MeasPtr> vis;
        for (const auto& m : app.ms)
            if (m->visible) vis.push_back(m);
        if (vis.empty()) return noData(*c, app.ms.empty() ? kNoMeas : "No measurement is visible (tick them in the list).");
        FrOptions o;
        o.smoothing = smoothingOf(sm);
        o.applyEq = checked(eq);
        o.ppo = 96;
        bool nm = checked(norm);
        double nf = spinValue(normHz), rng = spinValue(range);
        runAsync<std::vector<FreqResponse>>(
            c->token,
            [vis, o] {
                std::vector<FreqResponse> out(vis.size());
                parallelFor(vis.size(), [&](size_t i) { out[i] = frequencyResponse(*vis[i], o); });
                return out;
            },
            [c, vis, nm, nf, rng](std::vector<FreqResponse>& rs) {
                std::vector<Trace> t;
                double mx = -1e300, hi = 0;
                for (size_t i = 0; i < rs.size(); i++) {
                    auto& r = rs[i];
                    if (nm && !r.f.empty()) {
                        size_t k = size_t(std::lower_bound(r.f.begin(), r.f.end(), nf) - r.f.begin());
                        k = std::min(k, r.f.size() - 1);
                        double off = r.db[k];
                        for (auto& d : r.db) d -= off;
                    }
                    hi = std::max(hi, homeHz(vis[i]));
                    mx = std::max(mx, maxIn(r.f, r.db, 15, 20000));
                    t.push_back({vis[i]->name, r.f, r.db, vis[i]->color, 1.4});
                }
                double top = topOf(mx);
                c->plot->setX(Scale::Log, 15, hi, "Hz");
                c->plot->setY(top - rng, top, nm ? "dB (relative)" : unitOf(vis[0]));
                c->plot->setY2(false);
                c->plot->setTraces(std::move(t));
            });
    };
    for (GtkWidget* w : {sm, range, normHz}) onChanged(w, v.update);
    for (GtkWidget* w : {eq, norm}) onToggled(w, v.update);
    v.png = [c](const std::string& p) { return c->plot->renderPng(p, 1400, 800); };
    v.hasData = [c] { return c->plot->hasData(); };
    return v;
}

// ---------------------------------------------------------------- Distortion
View distortionView(App& app) {
    auto c = makeCtx(app);
    GtkWidget* sm = smoothingCombo({SmoothingType::Fraction, 1.0 / 6.0});
    GtkWidget* mode = combo({"Absolute (dB)", "Relative to fundamental (dB)", "Percent"}, 0);
    GtkWidget* orders = spin(2, 9, 1, 5, 0);
    addToBar(*c, "", sm);
    addToBar(*c, "", mode);
    addToBar(*c, "Harmonics up to", orders);
    View v{"distortion", "Distortion", c->box, nullptr, nullptr, nullptr};
    v.update = [c, sm, mode, orders] {
        auto m = c->app->current();
        if (!m) return noData(*c, kNoMeas);
        if (!m->hasSweep) return noData(*c, "Distortion needs a sweep measurement (not available for imported data).");
        Smoothing s = smoothingOf(sm);
        int md = comboIndex(mode), maxOrder = int(spinValue(orders));
        runAsync<DistortionResult>(
            c->token, [m, s, maxOrder] { return harmonicDistortion(*m, maxOrder, s, 15, 20000, 48); },
            [c, m, md, maxOrder](DistortionResult& d) {
                std::vector<Trace> t;
                double top = -1e300;
                auto conv = [&](const std::vector<double>& h) {
                    std::vector<double> y(h.size());
                    for (size_t i = 0; i < h.size(); i++) {
                        double rel = h[i] - d.fundamentalDb[i];
                        y[i] = md == 0 ? h[i] : md == 1 ? rel : 100.0 * std::pow(10.0, rel / 20.0);
                    }
                    return y;
                };
                if (md == 0) {
                    t.push_back({"Fundamental", d.f, d.fundamentalDb, m->color, 1.8});
                    top = maxIn(d.f, d.fundamentalDb, 15, 20000);
                }
                std::vector<double> thd(d.f.size());
                for (size_t i = 0; i < thd.size(); i++)
                    thd[i] = md == 2 ? d.thdPct[i]
                                     : (md == 1 ? 20 * std::log10(d.thdPct[i] / 100 + 1e-12)
                                                : d.fundamentalDb[i] + 20 * std::log10(d.thdPct[i] / 100 + 1e-12));
                t.push_back({"THD", d.f, thd, kGrey, 1.6, true});
                for (int k = 2; k <= maxOrder; k++) {
                    auto y = conv(d.harmonicDb[size_t(k - 2)]);
                    t.push_back({"H" + std::to_string(k), d.f, y, kHarmonicColors[(k - 2) % 8], 1.2});
                }
                c->plot->setX(Scale::Log, 15, 20000, "Hz");
                if (md == 0) c->plot->setY(topOf(top) - 100, topOf(top), unitOf(m));
                if (md == 1) c->plot->setY(-100, 0, "dB re fundamental");
                if (md == 2) c->plot->setY(0, 5, "%");
                c->plot->setY2(false);
                c->plot->setTraces(std::move(t));
            });
    };
    for (GtkWidget* w : {sm, mode, orders}) onChanged(w, v.update);
    v.png = [c](const std::string& p) { return c->plot->renderPng(p, 1400, 800); };
    v.hasData = [c] { return c->plot->hasData(); };
    return v;
}

// ---------------------------------------------------------------- Impulse / step
TimeCurve windowCurve(const Measurement& m, double fromMs, double toMs, double scale) {
    TimeCurve w;
    w.dtMs = 1000.0 / m.sampleRate;
    const IrWindow& win = m.window;
    long n = std::lround((toMs - fromMs) / w.dtMs);
    w.startMs = fromMs;
    w.y.resize(size_t(std::max(0L, n)));
    for (long i = 0; i < n; i++) {
        double t = fromMs + double(i) * w.dtMs - win.refMs;
        double g = 0;
        if (t < 0 && -t <= win.leftMs) g = windowTaper(win.leftShape, win.leftMs + t, win.leftMs);
        if (t >= 0 && t <= win.rightMs) g = windowTaper(win.rightShape, win.rightMs - t, win.rightMs);
        w.y[size_t(i)] = g * scale;
    }
    return w;
}

std::vector<double> timeAxis(const TimeCurve& c) {
    std::vector<double> x(c.y.size());
    for (size_t i = 0; i < x.size(); i++) x[i] = c.startMs + double(i) * c.dtMs;
    return x;
}

View impulseView(App& app, bool step) {
    auto c = makeCtx(app);
    GtkWidget* mode = step ? nullptr : combo({"Linear (%)", "Log (dB)", "ETC (dB)"}, 0);
    GtkWidget* showWin = check("Show window", !step);
    GtkWidget* from = spin(-5000, 0, 1, step ? -2 : -10, 1);
    GtkWidget* to = spin(1, 10000, 10, step ? 50 : 300, 0);
    if (mode) addToBar(*c, "", mode);
    addToBar(*c, "", showWin);
    addToBar(*c, "From (ms)", from);
    addToBar(*c, "to", to);
    View v{step ? "step" : "impulse", step ? "Step" : "Impulse", c->box, nullptr, nullptr, nullptr};
    v.update = [c, mode, showWin, from, to, step] {
        auto m = c->app->current();
        if (!m) return noData(*c, kNoMeas);
        int md = step ? 3 : comboIndex(mode);
        double a = spinValue(from), b = spinValue(to);
        bool sw = checked(showWin);
        ImpulseMode im = md == 0 ? ImpulseMode::Linear : md == 1 ? ImpulseMode::LogMag : md == 2 ? ImpulseMode::Etc : ImpulseMode::Step;
        // Read a little beyond the view so panning shows data.
        double span = b - a;
        double ra = a - span, rb = b + span;
        runAsync<TimeCurve>(c->token, [m, ra, rb, im] { return impulseCurve(*m, ra, rb, im); },
                            [c, m, a, b, md, sw](TimeCurve& tc) {
                                std::vector<Trace> t;
                                auto x = timeAxis(tc);
                                double mx = 0;
                                for (double y : tc.y)
                                    if (std::isfinite(y)) mx = std::max(mx, md == 0 || md == 3 ? std::fabs(y) : y);
                                t.push_back({m->name, x, tc.y, m->color, 1.2});
                                if (sw && m->hasIr()) {
                                    double scale = (md == 0 || md == 3) ? mx : 1.0;
                                    TimeCurve w = windowCurve(*m, x.empty() ? a : x.front(), x.empty() ? b : x.back(), scale);
                                    if (md == 1 || md == 2)
                                        for (auto& y : w.y) y = (y > 0 ? 20 * std::log10(y) : -400) + std::ceil((mx + 5) / 10) * 10;
                                    t.push_back({"Window", timeAxis(w), w.y, kGrey, 1.0, true});
                                }
                                c->plot->setX(Scale::Linear, a, b, "ms");
                                if (md == 0 || md == 3)
                                    c->plot->setY(-mx * 1.1, mx * 1.1, md == 3 ? "step %" : "%FS");
                                else {
                                    double top = std::ceil((mx + 5) / 10) * 10;
                                    c->plot->setY(top - 100, top, unitOf(m));
                                }
                                c->plot->setY2(false);
                                c->plot->setTraces(std::move(t));
                            });
    };
    if (mode) onChanged(mode, v.update);
    onToggled(showWin, v.update);
    onChanged(from, v.update);
    onChanged(to, v.update);
    v.png = [c](const std::string& p) { return c->plot->renderPng(p, 1400, 800); };
    v.hasData = [c] { return c->plot->hasData(); };
    return v;
}

// ---------------------------------------------------------------- Group delay
View groupDelayView(App& app) {
    auto c = makeCtx(app);
    GtkWidget* sm = smoothingCombo({SmoothingType::Fraction, 1.0 / 6.0});
    GtkWidget* excess = check("Excess group delay", false);
    GtkWidget* eq = check("With EQ", false);
    addToBar(*c, "", sm);
    addToBar(*c, "", excess);
    addToBar(*c, "", eq);
    View v{"group-delay", "Group Delay", c->box, nullptr, nullptr, nullptr};
    v.update = [c, sm, excess, eq] {
        auto m = c->app->current();
        if (!m) return noData(*c, kNoMeas);
        FrOptions o;
        o.smoothing = smoothingOf(sm);
        o.minPhase = checked(excess);
        o.applyEq = checked(eq);
        o.ppo = 96;
        bool ex = checked(excess);
        runAsync<FreqResponse>(c->token, [m, o] { return frequencyResponse(*m, o); },
                               [c, m, ex](FreqResponse& r) {
                                   std::vector<Trace> t;
                                   t.push_back({m->name + " group delay", r.f, r.gdMs, m->color, 1.5});
                                   if (ex) t.push_back({"Excess group delay", r.f, r.excessGdMs, 0xd6336c, 1.2, true});
                                   std::vector<double> mid;
                                   for (size_t i = 0; i < r.f.size(); i++)
                                       if (r.f[i] > 200 && r.f[i] < 10000 && std::isfinite(r.gdMs[i])) mid.push_back(r.gdMs[i]);
                                   double med = 0;
                                   if (!mid.empty()) {
                                       std::nth_element(mid.begin(), mid.begin() + long(mid.size() / 2), mid.end());
                                       med = mid[mid.size() / 2];
                                   }
                                   c->plot->setX(Scale::Log, 15, homeHz(m), "Hz");
                                   c->plot->setY(std::floor(med / 10) * 10 - 20, std::floor(med / 10) * 10 + 80, "ms");
                                   c->plot->setY2(false);
                                   c->plot->setTraces(std::move(t));
                               });
    };
    onChanged(sm, v.update);
    onToggled(excess, v.update);
    onToggled(eq, v.update);
    v.png = [c](const std::string& p) { return c->plot->renderPng(p, 1400, 800); };
    v.hasData = [c] { return c->plot->hasData(); };
    return v;
}

// ---------------------------------------------------------------- RT60
View rt60View(App& app) {
    auto c = makeCtx(app);
    GtkWidget* third = combo({"Octave bands", "Third-octave bands"}, 0);
    GtkWidget* show = combo({"Decay times", "Decay curves (Schroeder)"}, 0);
    addToBar(*c, "", third);
    addToBar(*c, "", show);
    // Table below the graph.
    GtkListStore* store = gtk_list_store_new(10, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING,
                                             G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING);
    GtkWidget* tv = gtk_tree_view_new_with_model(GTK_TREE_MODEL(store));
    g_object_unref(store);
    const char* cols[] = {"Band", "EDT s", "T20 s", "T30 s", "Topt s", "C50 dB", "C80 dB", "D50 %", "Ts ms", "Noise dB"};
    for (int i = 0; i < 10; i++) {
        GtkCellRenderer* rd = gtk_cell_renderer_text_new();
        if (i) g_object_set(rd, "xalign", 1.0, nullptr);
        GtkTreeViewColumn* col = gtk_tree_view_column_new_with_attributes(cols[i], rd, "text", i, nullptr);
        gtk_tree_view_column_set_expand(col, TRUE);
        gtk_tree_view_append_column(GTK_TREE_VIEW(tv), col);
    }
    GtkWidget* sw = scrolled(tv, 150);
    gtk_box_pack_start(GTK_BOX(c->box), sw, FALSE, FALSE, 0);
    View v{"rt60", "RT60", c->box, nullptr, nullptr, nullptr};
    v.update = [c, third, show, store] {
        auto m = c->app->current();
        gtk_list_store_clear(store);
        if (!m) return noData(*c, kNoMeas);
        if (!m->hasIr()) return noData(*c, "Decay analysis needs an impulse response.");
        DecaySettings ds;
        ds.thirdOctave = comboIndex(third) == 1;
        ds.fMin = ds.thirdOctave ? 50 : 63;
        ds.fMax = ds.thirdOctave ? 10000 : 8000;
        bool curves = comboIndex(show) == 1;
        runAsync<std::vector<DecayBand>>(
            c->token, [m, ds] { return decayAnalysis(*m, ds); },
            [c, store, curves](std::vector<DecayBand>& bands) {
                auto num = [](double v, int d) { return v <= 0 ? std::string("–") : fmtNum(v, d); };
                for (const auto& b : bands) {
                    GtkTreeIter it;
                    gtk_list_store_append(store, &it);
                    std::string name = b.fc == 0 ? "Broadband" : nominalBandName(b.fc);
                    gtk_list_store_set(store, &it, 0, name.c_str(), 1, num(b.edt, 3).c_str(), 2, num(b.t20, 3).c_str(), 3,
                                       num(b.t30, 3).c_str(), 4, num(b.topt, 3).c_str(), 5, fmtNum(b.c50, 1).c_str(), 6,
                                       fmtNum(b.c80, 1).c_str(), 7, fmtNum(b.d50 * 100, 0).c_str(), 8, fmtNum(b.tsMs, 1).c_str(),
                                       9, fmtNum(b.noiseDb, 1).c_str(), -1);
                }
                std::vector<Trace> t;
                if (!curves) {
                    std::vector<double> f, edt, t20, t30;
                    double mx = 0.1;
                    for (const auto& b : bands) {
                        if (b.fc == 0) continue;
                        f.push_back(b.fc);
                        auto val = [](double x) { return x > 0 ? x : std::nan(""); };
                        edt.push_back(val(b.edt));
                        t20.push_back(val(b.t20));
                        t30.push_back(val(b.t30));
                        mx = std::max({mx, b.edt, b.t20, b.t30});
                    }
                    t.push_back({"T30", f, t30, 0x1f77b4, 1.5, false, false, TraceStyle::Bars});
                    t.push_back({"T20", f, t20, 0xe8590c, 2.0, false, false, TraceStyle::Line});
                    t.push_back({"EDT", f, edt, 0x2f9e44, 2.0, true, false, TraceStyle::Line});
                    c->plot->setX(Scale::Log, bands.size() > 1 ? bands[1].fc / 1.5 : 40, bands.empty() ? 10000 : bands.back().fc * 1.5,
                                  "Hz");
                    c->plot->setY(0, std::ceil(mx * 12) / 10, "s");
                } else {
                    size_t k = 0;
                    double tmax = 100;
                    for (const auto& b : bands) {
                        std::vector<double> x(b.schroederDb.size());
                        for (size_t i = 0; i < x.size(); i++) x[i] = double(i) * b.dtMs;
                        std::string name = b.fc == 0 ? "Broadband" : nominalBandName(b.fc) + " Hz";
                        uint32_t col = b.fc == 0 ? kGrey : kHarmonicColors[k++ % 8];
                        t.push_back({name, x, b.schroederDb, col, 1.4});
                        tmax = std::max(tmax, b.crossMs);
                    }
                    c->plot->setX(Scale::Linear, 0, std::min(3000.0, tmax * 1.2), "ms");
                    c->plot->setY(-80, 5, "dB");
                }
                c->plot->setY2(false);
                c->plot->setTraces(std::move(t));
            });
    };
    onChanged(third, v.update);
    onChanged(show, v.update);
    v.png = [c](const std::string& p) { return c->plot->renderPng(p, 1400, 800); };
    v.hasData = [c] { return c->plot->hasData(); };
    return v;
}

// ---------------------------------------------------------------- Spectrogram
View spectrogramView(App& app) {
    auto c = makeCtx(app);
    GtkWidget* win = spin(5, 1000, 5, 100, 0);
    GtkWidget* from = spin(-500, 0, 10, -20, 0);
    GtkWidget* to = spin(10, 5000, 50, 500, 0);
    GtkWidget* range = spin(20, 150, 5, 60, 0);
    addToBar(*c, "Window (ms)", win);
    addToBar(*c, "From (ms)", from);
    addToBar(*c, "to", to);
    addToBar(*c, "Range (dB)", range);
    View v{"spectrogram", "Spectrogram", c->box, nullptr, nullptr, nullptr};
    v.update = [c, win, from, to, range] {
        auto m = c->app->current();
        if (!m) return noData(*c, kNoMeas);
        SpectrogramSettings s;
        s.windowMs = spinValue(win);
        s.startMs = spinValue(from);
        s.endMs = spinValue(to);
        double rng = spinValue(range);
        runAsync<Spectrogram>(c->token, [m, s] { return spectrogram(*m, s); },
                              [c, m, rng, s](Spectrogram& sg) {
                                  if (sg.f.empty()) return noData(*c, "Nothing to show.");
                                  HeatMap h;
                                  h.x = sg.timesMs;
                                  h.y = sg.f;
                                  h.z = std::move(sg.db);
                                  double top = std::ceil(sg.maxDb);
                                  c->plot->setX(Scale::Linear, s.startMs, s.endMs, "ms");
                                  c->plot->setY(sg.f.front(), sg.f.back(), "Hz");
                                  c->plot->setY2(false);
                                  c->plot->setZRange(top - rng, top);
                                  c->plot->setHeatMap(std::move(h));
                              });
    };
    for (GtkWidget* w : {win, from, to, range}) onChanged(w, v.update);
    v.png = [c](const std::string& p) { return c->plot->renderPng(p, 1400, 800); };
    v.hasData = [c] { return c->plot->hasData(); };
    return v;
}

// ---------------------------------------------------------------- Waterfall
View waterfallView(App& app) {
    auto c = makeCtx(app);
    GtkWidget* range = spin(10, 2000, 10, 300, 0);
    GtkWidget* win = spin(10, 2000, 10, 300, 0);
    GtkWidget* slices = spin(5, 100, 1, 30, 0);
    GtkWidget* sm = smoothingCombo({SmoothingType::Fraction, 1.0 / 12.0});
    GtkWidget* fmax = spin(100, 24000, 100, 500, 0);
    GtkWidget* db = spin(10, 120, 5, 40, 0);
    addToBar(*c, "Time (ms)", range);
    addToBar(*c, "Window (ms)", win);
    addToBar(*c, "Slices", slices);
    addToBar(*c, "", sm);
    addToBar(*c, "Up to (Hz)", fmax);
    addToBar(*c, "Range (dB)", db);
    View v{"waterfall", "Waterfall", c->box, nullptr, nullptr, nullptr};
    v.update = [c, range, win, slices, sm, fmax, db] {
        auto m = c->app->current();
        if (!m) return noData(*c, kNoMeas);
        WaterfallSettings s;
        s.timeRangeMs = spinValue(range);
        s.windowMs = spinValue(win);
        s.slices = int(spinValue(slices));
        s.smoothing = smoothingOf(sm);
        s.f1 = 15;
        s.f2 = std::min(spinValue(fmax) * 1.5, m->sampleRate / 2);
        double hi = spinValue(fmax), rng = spinValue(db);
        runAsync<Waterfall>(c->token, [m, s] { return waterfall(*m, s); },
                            [c, m, hi, rng](Waterfall& w) {
                                Waterfall3D d;
                                d.f = w.f;
                                d.t = w.timesMs;
                                d.z = std::move(w.db);
                                double mx = -1e300;
                                for (const auto& z : d.z) mx = std::max(mx, maxIn(d.f, z, 15, hi));
                                double top = topOf(mx);
                                c->plot->setX(Scale::Log, 15, hi, "Hz");
                                c->plot->setY(top - rng, top, unitOf(m));
                                c->plot->setY2(false);
                                c->plot->setWaterfall(std::move(d));
                            });
    };
    for (GtkWidget* w : {range, win, slices, sm, fmax, db}) onChanged(w, v.update);
    v.png = [c](const std::string& p) { return c->plot->renderPng(p, 1400, 800); };
    v.hasData = [c] { return c->plot->hasData(); };
    return v;
}

}  // namespace

std::vector<View> createViews(App& app) {
    std::vector<View> v;
    v.push_back(splView(app));
    v.push_back(allSplView(app));
    v.push_back(distortionView(app));
    v.push_back(impulseView(app, false));
    v.push_back(impulseView(app, true));
    v.push_back(groupDelayView(app));
    v.push_back(rt60View(app));
    v.push_back(spectrogramView(app));
    v.push_back(waterfallView(app));
    return v;
}

}  // namespace eqmgui
