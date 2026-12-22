// Alignment tool, trace arithmetic / averages, room simulator and the IR windows dialog.
#include <algorithm>
#include <cmath>

#include "analysis.hpp"
#include "app.hpp"
#include "arith.hpp"
#include "plot.hpp"
#include "roomsim.hpp"
#include "textutil.hpp"
#include "widgets.hpp"

using namespace eqm;

namespace eqmgui {

namespace {

void fillMeasCombo(App& app, GtkWidget* c, int active) {
    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(c));
    for (size_t i = 0; i < app.ms.size(); i++)
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(c), std::to_string(i).c_str(),
                                  (std::to_string(i + 1) + ": " + app.ms[i]->name).c_str());
    gtk_combo_box_set_active(GTK_COMBO_BOX(c), std::min(active, int(app.ms.size()) - 1));
}

MeasPtr measOf(App& app, GtkWidget* c) {
    int i = comboIndex(c);
    return i >= 0 && i < int(app.ms.size()) ? app.ms[size_t(i)] : nullptr;
}

// ------------------------------------------------------------------ Alignment
struct AlignState {
    App* app;
    GtkWidget *win, *a, *b, *delay, *invert, *gain, *from, *to, *phase, *info;
    std::unique_ptr<Plot> plot;
    std::shared_ptr<int> token = std::make_shared<int>(0);
    int listener = 0;
    bool loading = false;
};

void alignRedraw(AlignState& s) {
    if (s.loading) return;
    auto A = measOf(*s.app, s.a), B = measOf(*s.app, s.b);
    if (!A || !B) {
        s.plot->clear();
        s.plot->setMessage("Needs two measurements (e.g. a main speaker and a subwoofer).");
        return;
    }
    double d = spinValue(s.delay), g = spinValue(s.gain);
    bool inv = checked(s.invert), ph = checked(s.phase);
    struct R {
        FreqResponse a, b, sum;
        std::string err;
    };
    runAsync<R>(
        s.token,
        [A, B, d, g, inv] {
            R r;
            FrOptions o;
            o.smoothing = {SmoothingType::Fraction, 1.0 / 12.0};
            o.ppo = 48;
            r.a = frequencyResponse(*A, o);
            Measurement bb = *B;
            for (auto& v : bb.ir) v *= float(dbToLin(g) * (inv ? -1 : 1));
            for (auto& v : bb.frDb) v += g;
            r.b = frequencyResponse(bb, o);
            for (size_t i = 0; i < r.b.f.size(); i++)
                r.b.phaseDeg[i] = wrapDeg(r.b.phaseDeg[i] - 360.0 * r.b.f[i] * d / 1000.0 + (inv && !B->hasIr() ? 180 : 0));
            Measurement sum;
            if (alignedSum(*A, *B, d, inv, g, sum, r.err)) r.sum = frequencyResponse(sum, o);
            return r;
        },
        [&s, A, B, ph](R& r) {
            if (!r.err.empty()) {
                s.plot->clear();
                s.plot->setMessage(r.err);
                return;
            }
            std::vector<Trace> t = {{A->name, r.a.f, r.a.db, A->color, 1.3},
                                    {B->name + " (aligned)", r.b.f, r.b.db, B->color, 1.3},
                                    {"Sum", r.sum.f, r.sum.db, 0x2f9e44, 2.0}};
            if (ph) {
                t.push_back({A->name + " phase", r.a.f, r.a.phaseDeg, A->color, 0.9, true, true});
                t.push_back({B->name + " phase", r.b.f, r.b.phaseDeg, B->color, 0.9, true, true});
            }
            double mx = -1e300;
            for (size_t i = 0; i < r.sum.f.size(); i++)
                if (r.sum.f[i] > 15 && r.sum.f[i] < 20000) mx = std::max(mx, r.sum.db[i]);
            double top = std::ceil((mx + 6) / 5) * 5;
            s.plot->setX(Scale::Log, 15, 20000, "Hz");
            s.plot->setY(top - 60, top, "dB");
            s.plot->setY2(ph, -180, 180, "deg");
            s.plot->setRegions({{spinValue(s.from), spinValue(s.to), 0x2f9e44, 0.07}});
            s.plot->setTraces(std::move(t));
        });
}

// ------------------------------------------------------------------ Arithmetic
struct ArithState {
    App* app;
    GtkWidget *win, *a, *op, *b, *merge, *avgBox, *mode;
    std::vector<GtkWidget*> avgChecks;
    int listener = 0;
};

void arithRefresh(ArithState& s) {
    fillMeasCombo(*s.app, s.a, std::max(0, s.app->selected));
    fillMeasCombo(*s.app, s.b, std::min(int(s.app->ms.size()) - 1, std::max(0, s.app->selected) + 1));
    for (auto* c : s.avgChecks) gtk_widget_destroy(c);
    s.avgChecks.clear();
    for (size_t i = 0; i < s.app->ms.size(); i++) {
        GtkWidget* c = check(std::to_string(i + 1) + ": " + s.app->ms[i]->name, false);
        s.avgChecks.push_back(c);
        gtk_box_pack_start(GTK_BOX(s.avgBox), c, FALSE, FALSE, 0);
    }
    gtk_widget_show_all(s.avgBox);
}

// ------------------------------------------------------------------ Room simulator
struct RoomState {
    App* app;
    GtkWidget *win, *dims[3], *src[3], *lis[3], *absorb, *modes;
    std::unique_ptr<Plot> plot;
    std::shared_ptr<int> token = std::make_shared<int>(0);
};

RoomSimParams roomParams(RoomState& s) {
    RoomSimParams p;
    p.length = spinValue(s.dims[0]);
    p.width = spinValue(s.dims[1]);
    p.height = spinValue(s.dims[2]);
    p.source = {spinValue(s.src[0]), spinValue(s.src[1]), spinValue(s.src[2])};
    p.listener = {spinValue(s.lis[0]), spinValue(s.lis[1]), spinValue(s.lis[2])};
    p.absorption = spinValue(s.absorb);
    p.lengthS = 1.0;
    p.sampleRate = 48000;
    return p;
}

Measurement roomMeasurement(const RoomSimParams& p) {
    auto h = roomImpulse(p);
    Measurement m;
    m.name = "Room sim " + formatDouble(p.length, 3) + "x" + formatDouble(p.width, 3) + "x" + formatDouble(p.height, 3);
    m.date = nowIso();
    m.sampleRate = p.sampleRate;
    m.ir.assign(h.begin(), h.end());
    m.t0 = 0;
    m.window.leftMs = 0;
    m.window.refMs = m.peakMs();
    m.notes = "Simulated room, source (" + formatDouble(p.source.x, 3) + ", " + formatDouble(p.source.y, 3) + ", " +
              formatDouble(p.source.z, 3) + "), listener (" + formatDouble(p.listener.x, 3) + ", " + formatDouble(p.listener.y, 3) +
              ", " + formatDouble(p.listener.z, 3) + "), absorption " + formatDouble(p.absorption, 3);
    return m;
}

void roomRedraw(RoomState& s) {
    RoomSimParams p = roomParams(s);
    std::string ms;
    auto modes = roomModes(p, 200);
    for (size_t i = 0; i < modes.size() && i < 30; i++)
        ms += fmtNum(modes[i].f, 1) + " Hz (" + std::to_string(modes[i].nx) + "," + std::to_string(modes[i].ny) + "," +
              std::to_string(modes[i].nz) + ")" + ((i + 1) % 5 == 0 ? "\n" : "   ");
    ms += "\nRT60 (Eyring) " + fmtNum(eyringRt60(p), 2) + " s, Schroeder frequency " +
          fmtNum(2000 * std::sqrt(eyringRt60(p) / (p.length * p.width * p.height)), 0) + " Hz";
    gtk_label_set_text(GTK_LABEL(s.modes), ms.c_str());
    runAsync<FreqResponse>(s.token,
                           [p] {
                               FrOptions o;
                               o.smoothing = {SmoothingType::Fraction, 1.0 / 24.0};
                               o.ppo = 96;
                               o.f1 = 10;
                               o.f2 = 1000;
                               return frequencyResponse(roomMeasurement(p), o);
                           },
                           [&s, modes](FreqResponse& r) {
                               double mx = -1e300;
                               for (double d : r.db) mx = std::max(mx, d);
                               double top = std::ceil((mx + 6) / 5) * 5;
                               std::vector<std::pair<double, uint32_t>> lines;
                               for (const auto& m : modes)
                                   if (m.f < 300) {
                                       int axes = (m.nx > 0) + (m.ny > 0) + (m.nz > 0);
                                       lines.push_back({m.f, axes == 1 ? 0xd6336c : axes == 2 ? 0xf59f00 : 0x868e96});
                                   }
                               s.plot->setX(Scale::Log, 15, 300, "Hz");
                               s.plot->setY(top - 50, top, "dB");
                               s.plot->setVLines(lines);
                               s.plot->setTraces({{"Simulated response at the listener", r.f, r.db, 0x1f77b4, 1.8}});
                           });
}

// ------------------------------------------------------------------ IR windows
struct WinState {
    App* app;
    GtkWidget *win, *lShape, *lMs, *rShape, *rMs, *ref, *fdw, *cycles, *name;
    std::unique_ptr<Plot> plot;
    int listener = 0;
    bool loading = false;
};

const std::vector<std::pair<std::string, std::string>> kShapes = {{"rect", "Rectangular"},
                                                                  {"hann", "Hann"},
                                                                  {"tukey0.25", "Tukey 0.25"},
                                                                  {"tukey0.5", "Tukey 0.5"},
                                                                  {"blackman-harris", "Blackman-Harris"}};

IrWindow windowOf(WinState& s) {
    IrWindow w;
    windowShapeFromName(comboId(s.lShape), w.leftShape);
    windowShapeFromName(comboId(s.rShape), w.rightShape);
    w.leftMs = spinValue(s.lMs);
    w.rightMs = spinValue(s.rMs);
    w.refMs = spinValue(s.ref);
    w.freqDependent = checked(s.fdw);
    w.fdwCycles = spinValue(s.cycles);
    return w;
}

void winPreview(WinState& s) {
    auto m = s.app->current();
    if (!m || !m->hasIr()) {
        s.plot->clear();
        s.plot->setMessage(m ? "Imported frequency responses have no impulse response to window." : "No measurement.");
        return;
    }
    IrWindow w = windowOf(s);
    double a = w.refMs - w.leftMs - 5, b = w.refMs + w.rightMs + 20;
    auto c = impulseCurve(*m, a, b, ImpulseMode::Etc);
    std::vector<double> x(c.y.size()), win(c.y.size());
    double mx = -1e300;
    for (size_t i = 0; i < x.size(); i++) {
        x[i] = c.startMs + double(i) * c.dtMs;
        mx = std::max(mx, c.y[i]);
    }
    double top = std::ceil((mx + 5) / 10) * 10;
    for (size_t i = 0; i < x.size(); i++) {
        double t = x[i] - w.refMs, g = 0;
        if (t < 0 && -t <= w.leftMs) g = windowTaper(w.leftShape, w.leftMs + t, w.leftMs);
        if (t >= 0 && t <= w.rightMs) g = windowTaper(w.rightShape, w.rightMs - t, w.rightMs);
        win[i] = g > 0 ? top + 20 * std::log10(g) : -1000;
    }
    s.plot->setX(Scale::Linear, a, b, "ms");
    s.plot->setY(top - 90, top, "dB");
    s.plot->setTraces({{m->name + " (ETC)", x, c.y, m->color, 1.0}, {"Window", x, win, 0x868e96, 1.6, true}});
}

void winLoad(WinState& s) {
    auto m = s.app->current();
    s.loading = true;
    gtk_label_set_text(GTK_LABEL(s.name), m ? m->name.c_str() : "No measurement");
    if (m) {
        gtk_combo_box_set_active_id(GTK_COMBO_BOX(s.lShape), windowShapeName(m->window.leftShape));
        gtk_combo_box_set_active_id(GTK_COMBO_BOX(s.rShape), windowShapeName(m->window.rightShape));
        setSpin(s.lMs, m->window.leftMs);
        setSpin(s.rMs, m->window.rightMs);
        setSpin(s.ref, m->window.refMs);
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(s.fdw), m->window.freqDependent);
        setSpin(s.cycles, m->window.fdwCycles);
    }
    s.loading = false;
    winPreview(s);
}

}  // namespace

void showAlignTool(App& app) {
    if (app.tools.count("align")) return (void)gtk_window_present(GTK_WINDOW(app.tools["align"]));
    auto* s = new AlignState();
    s->app = &app;
    s->win = toolWindow(GTK_WINDOW(app.window), "Alignment Tool", 1100, 680);
    GtkWidget* root = vbox(6, 8);
    GtkWidget* row1 = hbox(6);
    s->a = gtk_combo_box_text_new();
    s->b = gtk_combo_box_text_new();
    s->delay = spin(-100, 100, 0.01, 0, 3);
    s->invert = check("Invert B", false);
    s->gain = spin(-40, 40, 0.1, 0, 1);
    s->phase = check("Phase", false);
    for (auto [l, w] : std::vector<std::pair<const char*, GtkWidget*>>{
             {"A", s->a}, {"B", s->b}, {"Delay B (ms)", s->delay}, {"", s->invert}, {"Gain B (dB)", s->gain}, {"", s->phase}}) {
        if (*l) gtk_box_pack_start(GTK_BOX(row1), label(l), FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(row1), w, FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(root), row1, FALSE, FALSE, 0);
    GtkWidget* row2 = hbox(6);
    s->from = spin(10, 20000, 1, 60, 0);
    s->to = spin(10, 20000, 1, 120, 0);
    gtk_box_pack_start(GTK_BOX(row2), label("Align around (Hz)"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(row2), s->from, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(row2), label("to"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(row2), s->to, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(row2), button("_Auto align", [s] {
                           auto A = measOf(*s->app, s->a), B = measOf(*s->app, s->b);
                           if (!A || !B) return;
                           bool inv = false;
                           double d = autoAlignDelayMs(*A, *B, spinValue(s->from), spinValue(s->to), 30, true, inv);
                           s->loading = true;
                           setSpin(s->delay, d);
                           gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(s->invert), inv);
                           s->loading = false;
                           gtk_label_set_text(GTK_LABEL(s->info), ("Best summed level at delay " + fmtNum(d, 3) + " ms" +
                                                                   (inv ? ", B inverted" : "") + ". Positive delay = delay B.")
                                                                      .c_str());
                           alignRedraw(*s);
                       }),
                       FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(row2), button("Add _sum as measurement", [s] {
                         auto A = measOf(*s->app, s->a), B = measOf(*s->app, s->b);
                         if (!A || !B) return;
                         Measurement out;
                         std::string err;
                         if (!alignedSum(*A, *B, spinValue(s->delay), checked(s->invert), spinValue(s->gain), out, err))
                             return errorDialog(GTK_WINDOW(s->win), err);
                         s->app->add(std::move(out), false);
                     }),
                     FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), row2, FALSE, FALSE, 0);
    s->plot = std::make_unique<Plot>();
    gtk_box_pack_start(GTK_BOX(root), s->plot->widget(), TRUE, TRUE, 0);
    s->info = label("Pick the crossover region and press Auto align, or set the delay by hand.", true);
    gtk_box_pack_start(GTK_BOX(root), s->info, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(s->win), root);
    auto refresh = [s] {
        s->loading = true;
        int a = std::max(0, comboIndex(s->a)), b = comboIndex(s->b);
        fillMeasCombo(*s->app, s->a, a);
        fillMeasCombo(*s->app, s->b, b < 0 ? std::min(1, int(s->app->ms.size()) - 1) : b);
        s->loading = false;
        alignRedraw(*s);
    };
    refresh();
    s->listener = app.listen(refresh);
    for (GtkWidget* w : {s->a, s->b, s->delay, s->gain, s->from, s->to}) onChanged(w, [s] { alignRedraw(*s); });
    onToggled(s->invert, [s] { alignRedraw(*s); });
    onToggled(s->phase, [s] { alignRedraw(*s); });
    registerTool(app, "align", s->win, [s, &app] {
        app.unlisten(s->listener);
        *s->token = -1000000;
        delete s;
    });
}

void showArithmetic(App& app) {
    if (app.tools.count("arith")) return (void)gtk_window_present(GTK_WINDOW(app.tools["arith"]));
    auto* s = new ArithState();
    s->app = &app;
    s->win = toolWindow(GTK_WINDOW(app.window), "Trace Arithmetic", 560, 560);
    GtkWidget* root = vbox(8, 10);
    GtkWidget* g = grid();
    s->a = gtk_combo_box_text_new();
    s->b = gtk_combo_box_text_new();
    std::vector<std::string> ops;
    for (ArithOp op : {ArithOp::Add, ArithOp::Subtract, ArithOp::Multiply, ArithOp::Divide, ArithOp::MagDivide, ArithOp::Invert,
                       ArithOp::Merge})
        ops.push_back(arithOpName(op));
    s->op = combo(ops, 3);
    s->merge = spin(10, 20000, 10, 200, 0);
    gridRow(g, 0, "A", s->a);
    gridRow(g, 1, "Operation", s->op);
    gridRow(g, 2, "B", s->b);
    gridRow(g, 3, "Merge frequency (Hz)", s->merge);
    gtk_grid_attach(GTK_GRID(g),
                    label("A / B gives the correction (e.g. a speaker's response divided by a reference).\n"
                          "Merge B to A uses B below and A above the merge frequency (near-field + far-field).",
                          true),
                    0, 4, 3, 1);
    gtk_grid_attach(GTK_GRID(g), button("_Generate", [s] {
                        auto A = measOf(*s->app, s->a), B = measOf(*s->app, s->b);
                        if (!A) return;
                        ArithOp op = ArithOp(comboIndex(s->op));
                        if (!B && op != ArithOp::Invert) return;
                        Measurement out;
                        std::string err;
                        if (!arithmetic(*A, op == ArithOp::Invert ? *A : *B, op, out, err, spinValue(s->merge)))
                            return errorDialog(GTK_WINDOW(s->win), err);
                        s->app->add(std::move(out));
                    }),
                    0, 5, 1, 1);
    gtk_box_pack_start(GTK_BOX(root), frame("Arithmetic", g), FALSE, FALSE, 0);

    GtkWidget* av = vbox(6);
    s->avgBox = vbox(2);
    gtk_box_pack_start(GTK_BOX(av), scrolled(s->avgBox, 160), TRUE, TRUE, 0);
    GtkWidget* row = hbox(6);
    s->mode = combo({"Vector average (complex, keeps phase)", "dB average (magnitude)", "RMS average (power)"}, 1);
    gtk_box_pack_start(GTK_BOX(row), s->mode, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(row), button("_Average", [s] {
                           std::vector<const Measurement*> in;
                           for (size_t i = 0; i < s->avgChecks.size() && i < s->app->ms.size(); i++)
                               if (checked(s->avgChecks[i])) in.push_back(s->app->ms[i].get());
                           Measurement out;
                           std::string err;
                           int md = comboIndex(s->mode);
                           if (!average(in, md == 0 ? AverageMode::Vector : md == 1 ? AverageMode::Db : AverageMode::Rms, out, err))
                               return errorDialog(GTK_WINDOW(s->win), err);
                           s->app->add(std::move(out));
                       }),
                       FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(av), row, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(av), label("Vector averages of different microphone positions need the same timing reference.", true),
                       FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), frame("Averages (spatial averaging)", av), TRUE, TRUE, 0);
    gtk_container_add(GTK_CONTAINER(s->win), root);
    arithRefresh(*s);
    s->listener = app.listen([s] { arithRefresh(*s); });
    registerTool(app, "arith", s->win, [s, &app] {
        app.unlisten(s->listener);
        delete s;
    });
}

void showRoomSim(App& app) {
    if (app.tools.count("roomsim")) return (void)gtk_window_present(GTK_WINDOW(app.tools["roomsim"]));
    auto* s = new RoomState();
    s->app = &app;
    s->win = toolWindow(GTK_WINDOW(app.window), "Room Simulator", 1100, 700);
    GtkWidget* root = vbox(6, 8);
    RoomSimParams p;
    GtkWidget* g = grid();
    const char* axes[] = {"x (length)", "y (width)", "z (height)"};
    double dims[] = {p.length, p.width, p.height}, src[] = {p.source.x, p.source.y, p.source.z},
           lis[] = {p.listener.x, p.listener.y, p.listener.z};
    gtk_grid_attach(GTK_GRID(g), label(""), 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(g), heading("Room (m)"), 1, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(g), heading("Speaker (m)"), 2, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(g), heading("Listener (m)"), 3, 0, 1, 1);
    for (int i = 0; i < 3; i++) {
        s->dims[i] = spin(1, 50, 0.05, dims[i], 2);
        s->src[i] = spin(0.01, 50, 0.05, src[i], 2);
        s->lis[i] = spin(0.01, 50, 0.05, lis[i], 2);
        gtk_grid_attach(GTK_GRID(g), label(axes[i]), 0, i + 1, 1, 1);
        gtk_grid_attach(GTK_GRID(g), s->dims[i], 1, i + 1, 1, 1);
        gtk_grid_attach(GTK_GRID(g), s->src[i], 2, i + 1, 1, 1);
        gtk_grid_attach(GTK_GRID(g), s->lis[i], 3, i + 1, 1, 1);
    }
    s->absorb = spin(0.01, 0.95, 0.01, p.absorption, 2);
    gtk_grid_attach(GTK_GRID(g), label("Absorption"), 4, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(g), s->absorb, 5, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(g), button("_Add as measurement", [s] { s->app->add(roomMeasurement(roomParams(*s))); }), 4, 3, 2, 1);
    gtk_box_pack_start(GTK_BOX(root), g, FALSE, FALSE, 0);
    s->plot = std::make_unique<Plot>();
    gtk_box_pack_start(GTK_BOX(root), s->plot->widget(), TRUE, TRUE, 0);
    s->modes = label("");
    gtk_style_context_add_class(gtk_widget_get_style_context(s->modes), "eqm-mono");
    gtk_box_pack_start(GTK_BOX(root), label("Room modes (red axial, orange tangential, grey oblique):", true), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), s->modes, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(s->win), root);
    for (int i = 0; i < 3; i++)
        for (GtkWidget* w : {s->dims[i], s->src[i], s->lis[i]}) onChanged(w, [s] { roomRedraw(*s); });
    onChanged(s->absorb, [s] { roomRedraw(*s); });
    roomRedraw(*s);
    registerTool(app, "roomsim", s->win, [s] {
        *s->token = -1000000;
        delete s;
    });
}

void showWindowsDialog(App& app) {
    if (app.tools.count("windows")) return (void)gtk_window_present(GTK_WINDOW(app.tools["windows"]));
    auto* s = new WinState();
    s->app = &app;
    s->win = toolWindow(GTK_WINDOW(app.window), "IR Windows", 760, 600);
    GtkWidget* root = vbox(6, 8);
    s->name = heading("");
    gtk_box_pack_start(GTK_BOX(root), s->name, FALSE, FALSE, 0);
    GtkWidget* g = grid();
    s->lShape = comboIds(kShapes, "hann");
    s->rShape = comboIds(kShapes, "tukey0.25");
    s->lMs = spin(0, 5000, 1, 125, 2);
    s->rMs = spin(0.1, 10000, 10, 500, 2);
    s->ref = spin(-1000, 5000, 0.01, 0, 3);
    s->fdw = check("Frequency dependent window, cycles", false);
    s->cycles = spin(1, 100, 1, 15, 0);
    gridRow(g, 0, "Left window (ms)", s->lShape, s->lMs);
    gridRow(g, 1, "Right window (ms)", s->rShape, s->rMs);
    gridRow(g, 2, "Window reference (ms from t = 0)", s->ref);
    GtkWidget* row = hbox(6);
    gtk_box_pack_start(GTK_BOX(row), s->fdw, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(row), s->cycles, FALSE, FALSE, 0);
    gridRow(g, 3, "", row);
    gtk_box_pack_start(GTK_BOX(root), g, FALSE, FALSE, 0);
    GtkWidget* btns = hbox(6);
    gtk_box_pack_start(GTK_BOX(btns), button("Reference at the IR _peak", [s] {
                           if (auto m = s->app->current()) setSpin(s->ref, m->peakMs());
                       }),
                       FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(btns), button("_Gate reflections (5 ms)", [s] {
                           gtk_combo_box_set_active_id(GTK_COMBO_BOX(s->rShape), "tukey0.25");
                           setSpin(s->lMs, 1);
                           setSpin(s->rMs, 5);
                       }),
                       FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(btns), button("Apply to _all", [s] {
                         IrWindow w = windowOf(*s);
                         for (size_t i = 0; i < s->app->ms.size(); i++)
                             s->app->modify(int(i), [&](Measurement& m) {
                                 double ref = m.window.refMs;
                                 m.window = w;
                                 m.window.refMs = ref;  // keep each measurement's own reference
                             });
                         s->app->changed(false);
                     }),
                     FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), btns, FALSE, FALSE, 0);
    s->plot = std::make_unique<Plot>();
    gtk_box_pack_start(GTK_BOX(root), s->plot->widget(), TRUE, TRUE, 0);
    gtk_container_add(GTK_CONTAINER(s->win), root);
    auto apply = [s] {
        if (s->loading || s->app->selected < 0) return;
        IrWindow w = windowOf(*s);
        s->app->modify(s->app->selected, [&](Measurement& m) { m.window = w; });
        s->app->changed(false);
    };
    for (GtkWidget* w : {s->lShape, s->rShape, s->lMs, s->rMs, s->ref, s->cycles}) onChanged(w, apply);
    onToggled(s->fdw, apply);
    winLoad(*s);
    s->listener = app.listen([s] { winLoad(*s); });
    registerTool(app, "windows", s->win, [s, &app] {
        app.unlisten(s->listener);
        delete s;
    });
}

}  // namespace eqmgui
