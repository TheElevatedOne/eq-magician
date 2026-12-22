#include "plot.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace eqmgui {

namespace {

void rgb(cairo_t* cr, uint32_t c, double a = 1.0) {
    cairo_set_source_rgba(cr, ((c >> 16) & 255) / 255.0, ((c >> 8) & 255) / 255.0, (c & 255) / 255.0, a);
}

double niceStep(double range, int target) {
    if (range <= 0) return 1;
    double raw = range / std::max(1, target);
    double p = std::pow(10.0, std::floor(std::log10(raw)));
    double m = raw / p;
    double s = m < 1.5 ? 1 : m < 3.5 ? 2 : m < 7.5 ? 5 : 10;
    return s * p;
}

}  // namespace

void colorMap(double t, double& r, double& g, double& b) {
    // Perceptually ordered dark blue -> purple -> orange -> yellow (inferno-like) map.
    static const double k[][3] = {{0.00, 0.00, 0.02}, {0.12, 0.05, 0.33}, {0.38, 0.06, 0.43}, {0.62, 0.15, 0.38},
                                  {0.85, 0.30, 0.21}, {0.97, 0.55, 0.04}, {0.98, 0.83, 0.20}, {0.99, 1.00, 0.64}};
    const int n = 8;
    t = std::min(std::max(t, 0.0), 1.0) * (n - 1);
    int i = std::min(n - 2, int(t));
    double u = t - i;
    r = k[i][0] + (k[i + 1][0] - k[i][0]) * u;
    g = k[i][1] + (k[i + 1][1] - k[i][1]) * u;
    b = k[i][2] + (k[i + 1][2] - k[i][2]) * u;
}

std::string formatFreq(double f) {
    char b[32];
    if (f >= 1000)
        std::snprintf(b, sizeof b, "%gk", std::round(f / 10.0) / 100.0);
    else
        std::snprintf(b, sizeof b, "%g", std::round(f * 10.0) / 10.0);
    return b;
}

std::string formatAxis(double v, const std::string& unit, double step) {
    if (unit == "Hz") return formatFreq(v);
    char b[32];
    int dec = step >= 1 ? 0 : std::min(6, int(std::ceil(-std::log10(step))));
    if (std::fabs(v) < step * 1e-6) v = 0;
    std::snprintf(b, sizeof b, "%.*f", dec, v);
    return b;
}

Plot::Plot() {
    area_ = gtk_drawing_area_new();
    gtk_widget_set_size_request(area_, 300, 200);
    gtk_widget_set_hexpand(area_, TRUE);
    gtk_widget_set_vexpand(area_, TRUE);
    gtk_widget_add_events(area_, GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK | GDK_BUTTON_PRESS_MASK |
                                     GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK | GDK_LEAVE_NOTIFY_MASK);
    g_object_ref_sink(area_);
    g_signal_connect(area_, "draw", G_CALLBACK(onDraw), this);
    g_signal_connect(area_, "scroll-event", G_CALLBACK(onScroll), this);
    g_signal_connect(area_, "button-press-event", G_CALLBACK(onPress), this);
    g_signal_connect(area_, "button-release-event", G_CALLBACK(onRelease), this);
    g_signal_connect(area_, "motion-notify-event", G_CALLBACK(onMotion), this);
    g_signal_connect(area_, "leave-notify-event", G_CALLBACK(onLeave), this);
}

Plot::~Plot() {
    g_signal_handlers_disconnect_by_data(area_, this);
    g_object_unref(area_);
    if (heatImg_) cairo_surface_destroy(heatImg_);
}

void Plot::setX(Scale s, double min, double max, const std::string& unit) {
    bool changed = s != xs_ || unit != xUnit_ || min != hx0_ || max != hx1_;
    xs_ = s;
    hx0_ = min;
    hx1_ = max;
    xUnit_ = unit;
    if (!zoomed_ || !keepView_ || changed) {
        vx0_ = min;
        vx1_ = max;
        if (changed) zoomed_ = false;
    }
}

void Plot::setY(double min, double max, const std::string& unit) {
    bool changed = unit != yUnit_;
    hy0_ = min;
    hy1_ = max;
    yUnit_ = unit;
    if (!zoomed_ || !keepView_ || changed) {
        vy0_ = min;
        vy1_ = max;
    }
}

void Plot::setY2(bool on, double min, double max, const std::string& unit) {
    bool changed = on != y2_ || unit != y2Unit_;
    y2_ = on;
    hy20_ = min;
    hy21_ = max;
    y2Unit_ = unit;
    if (!zoomed_ || !keepView_ || changed) {
        vy20_ = min;
        vy21_ = max;
    }
}

void Plot::setTraces(std::vector<Trace> t) {
    mode_ = Mode::Traces;
    traces_ = std::move(t);
    redraw();
}

void Plot::setRegions(std::vector<Region> r) {
    regions_ = std::move(r);
    redraw();
}

void Plot::setVLines(std::vector<std::pair<double, uint32_t>> lines) {
    vlines_ = std::move(lines);
    redraw();
}

void Plot::setHeatMap(HeatMap h) {
    mode_ = Mode::Heat;
    heat_ = std::move(h);
    buildHeatImage();
    redraw();
}

void Plot::setWaterfall(Waterfall3D w) {
    mode_ = Mode::Waterfall;
    wf_ = std::move(w);
    redraw();
}

void Plot::setMessage(const std::string& m) {
    message_ = m;
    redraw();
}

void Plot::setZRange(double zMin, double zMax) {
    zMin_ = zMin;
    zMax_ = std::max(zMax, zMin + 1);
    if (mode_ == Mode::Heat) buildHeatImage();
    redraw();
}

void Plot::clear() {
    traces_.clear();
    regions_.clear();
    vlines_.clear();
    heat_ = HeatMap{};
    wf_ = Waterfall3D{};
    mode_ = Mode::Traces;
    redraw();
}

void Plot::resetView() {
    vx0_ = hx0_;
    vx1_ = hx1_;
    vy0_ = hy0_;
    vy1_ = hy1_;
    vy20_ = hy20_;
    vy21_ = hy21_;
    zoomed_ = false;
    redraw();
}

void Plot::redraw() { gtk_widget_queue_draw(area_); }

bool Plot::hasData() const {
    switch (mode_) {
        case Mode::Traces: return !traces_.empty();
        case Mode::Heat: return heatImg_ != nullptr;
        case Mode::Waterfall: return !wf_.z.empty();
    }
    return false;
}

void Plot::buildHeatImage() {
    if (heatImg_) {
        cairo_surface_destroy(heatImg_);
        heatImg_ = nullptr;
    }
    int cols = int(heat_.x.size()), rows = int(heat_.y.size());
    if (cols < 1 || rows < 1 || heat_.z.size() < size_t(cols) * size_t(rows)) return;
    heatImg_ = cairo_image_surface_create(CAIRO_FORMAT_RGB24, cols, rows);
    cairo_surface_flush(heatImg_);
    unsigned char* data = cairo_image_surface_get_data(heatImg_);
    int stride = cairo_image_surface_get_stride(heatImg_);
    for (int c = 0; c < cols; c++)
        for (int r = 0; r < rows; r++) {
            double z = heat_.z[size_t(c) * size_t(rows) + size_t(rows - 1 - r)];
            double t = (z - zMin_) / (zMax_ - zMin_);
            double R, G, B;
            colorMap(t, R, G, B);
            uint32_t* px = reinterpret_cast<uint32_t*>(data + r * stride) + c;
            *px = uint32_t(R * 255) << 16 | uint32_t(G * 255) << 8 | uint32_t(B * 255);
        }
    cairo_surface_mark_dirty(heatImg_);
}

Plot::Rect Plot::plotRect(int w, int h) const {
    double left = 58, right = (y2_ && mode_ == Mode::Traces) ? 58 : (mode_ == Mode::Heat ? 70 : 14);
    double top = 10, bottom = 30;
    return {left, top, std::max(10.0, w - left - right), std::max(10.0, h - top - bottom)};
}

double Plot::xToPx(double x, const Rect& r) const {
    if (xs_ == Scale::Log) {
        double a = std::log(std::max(vx0_, 1e-12)), b = std::log(std::max(vx1_, 1e-12));
        return r.x + (std::log(std::max(x, 1e-12)) - a) / (b - a) * r.w;
    }
    return r.x + (x - vx0_) / (vx1_ - vx0_) * r.w;
}

double Plot::pxToX(double px, const Rect& r) const {
    double t = (px - r.x) / r.w;
    if (xs_ == Scale::Log) return std::exp(std::log(vx0_) + t * (std::log(vx1_) - std::log(vx0_)));
    return vx0_ + t * (vx1_ - vx0_);
}

double Plot::yToPx(double y, const Rect& r, bool right) const {
    if (mode_ == Mode::Heat) {
        double a = std::log(std::max(vy0_, 1e-9)), b = std::log(std::max(vy1_, 1e-9));
        return r.y + r.h - (std::log(std::max(y, 1e-9)) - a) / (b - a) * r.h;
    }
    double a = right ? vy20_ : vy0_, b = right ? vy21_ : vy1_;
    return r.y + r.h - (y - a) / (b - a) * r.h;
}

double Plot::pxToY(double py, const Rect& r, bool right) const {
    double t = (r.y + r.h - py) / r.h;
    if (mode_ == Mode::Heat) return std::exp(std::log(vy0_) + t * (std::log(vy1_) - std::log(vy0_)));
    double a = right ? vy20_ : vy0_, b = right ? vy21_ : vy1_;
    return a + t * (b - a);
}

void Plot::themeColors() {
    GtkStyleContext* ctx = gtk_widget_get_style_context(area_);
    GdkRGBA fg, bg;
    gtk_style_context_get_color(ctx, gtk_style_context_get_state(ctx), &fg);
    if (!gtk_style_context_lookup_color(ctx, "theme_base_color", &bg) &&
        !gtk_style_context_lookup_color(ctx, "theme_bg_color", &bg))
        bg = {1, 1, 1, 1};
    fg_[0] = fg.red;
    fg_[1] = fg.green;
    fg_[2] = fg.blue;
    bg_[0] = bg.red;
    bg_[1] = bg.green;
    bg_[2] = bg.blue;
}

void Plot::setFg(cairo_t* cr, double alpha) const { cairo_set_source_rgba(cr, fg_[0], fg_[1], fg_[2], alpha); }

void Plot::draw(cairo_t* cr, int w, int h) {
    lastW_ = w;
    lastH_ = h;
    themeColors();
    cairo_set_source_rgb(cr, bg_[0], bg_[1], bg_[2]);
    cairo_paint(cr);
    cairo_select_font_face(cr, "sans-serif", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, 11);
    Rect r = plotRect(w, h);
    bool empty = (mode_ == Mode::Traces && traces_.empty()) || (mode_ == Mode::Heat && !heatImg_) ||
                 (mode_ == Mode::Waterfall && wf_.z.empty());
    if (empty && !message_.empty()) {
        setFg(cr, 0.6);
        cairo_set_font_size(cr, 14);
        cairo_text_extents_t te;
        cairo_text_extents(cr, message_.c_str(), &te);
        cairo_move_to(cr, w / 2.0 - te.width / 2, h / 2.0);
        cairo_show_text(cr, message_.c_str());
        return;
    }
    switch (mode_) {
        case Mode::Traces: drawTraces(cr, r); break;
        case Mode::Heat: drawHeat(cr, r); break;
        case Mode::Waterfall: drawWaterfall(cr, r); break;
    }
    if (boxZoom_ && dragging_) {
        cairo_rectangle(cr, std::min(dx0_, mx_), std::min(dy0_, my_), std::fabs(mx_ - dx0_), std::fabs(my_ - dy0_));
        setFg(cr, 0.12);
        cairo_fill_preserve(cr);
        setFg(cr, 0.6);
        cairo_set_line_width(cr, 1);
        cairo_stroke(cr);
    }
}

void Plot::drawXAxis(cairo_t* cr, const Rect& r, bool grid, bool labels) {
    cairo_set_line_width(cr, 1);
    std::vector<std::pair<double, bool>> ticks;  // value, labelled
    if (xs_ == Scale::Log) {
        double decades = std::log10(vx1_ / vx0_);
        for (int d = int(std::floor(std::log10(vx0_))); d <= int(std::ceil(std::log10(vx1_))); d++)
            for (int m = 1; m <= 9; m++) {
                double v = m * std::pow(10.0, d);
                if (v < vx0_ * 0.9999 || v > vx1_ * 1.0001) continue;
                bool lab = decades > 2.5 ? (m == 1 || m == 2 || m == 5) : (decades > 1.2 ? m != 7 && m != 9 : true);
                ticks.push_back({v, lab});
            }
    } else {
        double step = niceStep(vx1_ - vx0_, std::max(2, int(r.w / 70)));
        for (double v = std::ceil(vx0_ / step) * step; v <= vx1_ + step * 1e-6; v += step) ticks.push_back({v, true});
    }
    double step = xs_ == Scale::Log ? 1 : niceStep(vx1_ - vx0_, std::max(2, int(r.w / 70)));
    double lastLabel = -1e9;
    for (const auto& [v, lab] : ticks) {
        double px = std::round(xToPx(v, r)) + 0.5;
        if (grid) {
            setFg(cr, lab ? 0.16 : 0.07);
            cairo_move_to(cr, px, r.y);
            cairo_line_to(cr, px, r.y + r.h);
            cairo_stroke(cr);
        }
        if (lab && labels) {
            std::string s = formatAxis(v, xUnit_, step);
            cairo_text_extents_t te;
            cairo_text_extents(cr, s.c_str(), &te);
            if (px - te.width / 2 < lastLabel + 4) continue;
            setFg(cr, 0.85);
            cairo_move_to(cr, px - te.width / 2, r.y + r.h + 14);
            cairo_show_text(cr, s.c_str());
            lastLabel = px + te.width / 2;
        }
    }
    if (labels && !xUnit_.empty()) {
        setFg(cr, 0.6);
        cairo_text_extents_t te;
        cairo_text_extents(cr, xUnit_.c_str(), &te);
        cairo_move_to(cr, r.x + r.w - te.width, r.y + r.h + 27);
        cairo_show_text(cr, xUnit_.c_str());
    }
}

void Plot::drawYAxis(cairo_t* cr, const Rect& r, double y0, double y1, const std::string& unit, bool right, bool grid) {
    cairo_set_line_width(cr, 1);
    if (mode_ == Mode::Heat) {
        // Log frequency axis.
        double decades = std::log10(y1 / y0);
        for (int d = int(std::floor(std::log10(y0))); d <= int(std::ceil(std::log10(y1))); d++)
            for (int m : {1, 2, 5}) {
                double v = m * std::pow(10.0, d);
                if (v < y0 || v > y1) continue;
                if (decades > 2.5 && m != 1 && m != 2 && m != 5) continue;
                double py = std::round(yToPx(v, r, false)) + 0.5;
                setFg(cr, 0.85);
                std::string s = formatFreq(v);
                cairo_text_extents_t te;
                cairo_text_extents(cr, s.c_str(), &te);
                cairo_move_to(cr, r.x - te.width - 6, py + te.height / 2);
                cairo_show_text(cr, s.c_str());
                setFg(cr, 0.5);
                cairo_move_to(cr, r.x - 3, py);
                cairo_line_to(cr, r.x, py);
                cairo_stroke(cr);
            }
        return;
    }
    double step = niceStep(y1 - y0, std::max(2, int(r.h / 40)));
    for (double v = std::ceil(y0 / step) * step; v <= y1 + step * 1e-6; v += step) {
        double py = std::round(yToPx(v, r, right)) + 0.5;
        if (grid) {
            setFg(cr, std::fabs(v) < step * 1e-6 ? 0.3 : 0.16);
            cairo_move_to(cr, r.x, py);
            cairo_line_to(cr, r.x + r.w, py);
            cairo_stroke(cr);
        }
        std::string s = formatAxis(v, unit, step);
        cairo_text_extents_t te;
        cairo_text_extents(cr, s.c_str(), &te);
        setFg(cr, 0.85);
        cairo_move_to(cr, right ? r.x + r.w + 6 : r.x - te.width - 6, py + te.height / 2);
        cairo_show_text(cr, s.c_str());
    }
    if (!unit.empty()) {
        cairo_save(cr);
        setFg(cr, 0.6);
        cairo_text_extents_t te;
        cairo_text_extents(cr, unit.c_str(), &te);
        double x = right ? r.x + r.w + 52 : 12;
        cairo_move_to(cr, x, r.y + te.width);
        cairo_rotate(cr, -M_PI / 2);
        cairo_show_text(cr, unit.c_str());
        cairo_restore(cr);
    }
}

void Plot::drawTrace(cairo_t* cr, const Rect& r, const Trace& t) {
    const size_t n = std::min(t.x.size(), t.y.size());
    if (n == 0) return;
    const bool right = t.rightAxis && y2_;
    rgb(cr, t.color, t.alpha);
    cairo_set_line_width(cr, t.width);
    if (t.dashed) {
        double d[] = {5, 3};
        cairo_set_dash(cr, d, 2, 0);
    } else {
        cairo_set_dash(cr, nullptr, 0, 0);
    }
    // Visible index range (x is sorted ascending).
    size_t a = size_t(std::lower_bound(t.x.begin(), t.x.begin() + long(n), vx0_) - t.x.begin());
    size_t b = size_t(std::upper_bound(t.x.begin(), t.x.begin() + long(n), vx1_) - t.x.begin());
    a = a > 0 ? a - 1 : 0;
    b = std::min(n, b + 1);
    if (b <= a) return;
    if (t.style == TraceStyle::Bars) {
        double base = r.y + r.h;
        for (size_t i = a; i < b; i++) {
            if (!std::isfinite(t.y[i])) continue;
            double xl = i > 0 ? std::sqrt(t.x[i - 1] * t.x[i]) : t.x[i] / 1.06;
            double xr = i + 1 < n ? std::sqrt(t.x[i + 1] * t.x[i]) : t.x[i] * 1.06;
            if (xs_ == Scale::Linear) {
                xl = i > 0 ? (t.x[i - 1] + t.x[i]) / 2 : t.x[i];
                xr = i + 1 < n ? (t.x[i + 1] + t.x[i]) / 2 : t.x[i];
            }
            double p0 = xToPx(xl, r) + 1, p1 = xToPx(xr, r) - 1;
            double py = std::max(r.y, yToPx(t.y[i], r, right));
            cairo_rectangle(cr, p0, py, std::max(1.0, p1 - p0), base - py);
        }
        rgb(cr, t.color, 0.55 * t.alpha);
        cairo_fill_preserve(cr);
        rgb(cr, t.color, t.alpha);
        cairo_set_line_width(cr, 1);
        cairo_stroke(cr);
        return;
    }
    if (t.style == TraceStyle::Points) {
        for (size_t i = a; i < b; i++) {
            if (!std::isfinite(t.y[i])) continue;
            cairo_arc(cr, xToPx(t.x[i], r), yToPx(t.y[i], r, right), 2.5, 0, 2 * M_PI);
            cairo_fill(cr);
        }
        return;
    }
    if (b - a > size_t(r.w * 3)) {
        // Min/max per pixel column.
        int cols = int(r.w) + 1;
        std::vector<double> lo(size_t(cols), 1e300), hi(size_t(cols), -1e300);
        for (size_t i = a; i < b; i++) {
            if (!std::isfinite(t.y[i])) continue;
            int c = int(xToPx(t.x[i], r) - r.x);
            if (c < 0 || c >= cols) continue;
            lo[size_t(c)] = std::min(lo[size_t(c)], t.y[i]);
            hi[size_t(c)] = std::max(hi[size_t(c)], t.y[i]);
        }
        bool started = false;
        for (int c = 0; c < cols; c++) {
            if (lo[size_t(c)] > hi[size_t(c)]) continue;
            double px = r.x + c + 0.5;
            double y0 = yToPx(lo[size_t(c)], r, right), y1 = yToPx(hi[size_t(c)], r, right);
            if (!started) {
                cairo_move_to(cr, px, y0);
                started = true;
            } else {
                cairo_line_to(cr, px, y0);
            }
            cairo_line_to(cr, px, y1);
        }
        cairo_stroke(cr);
        return;
    }
    bool pen = false;
    for (size_t i = a; i < b; i++) {
        if (!std::isfinite(t.y[i])) {
            pen = false;
            continue;
        }
        double px = xToPx(t.x[i], r), py = yToPx(t.y[i], r, right);
        py = std::min(std::max(py, -1e4), 1e4);
        if (!pen)
            cairo_move_to(cr, px, py);
        else
            cairo_line_to(cr, px, py);
        pen = true;
    }
    cairo_stroke(cr);
    cairo_set_dash(cr, nullptr, 0, 0);
}

void Plot::drawTraces(cairo_t* cr, const Rect& r) {
    drawXAxis(cr, r, true);
    drawYAxis(cr, r, vy0_, vy1_, yUnit_, false, true);
    if (y2_) drawYAxis(cr, r, vy20_, vy21_, y2Unit_, true, false);
    cairo_save(cr);
    cairo_rectangle(cr, r.x, r.y, r.w, r.h);
    cairo_clip(cr);
    for (const auto& g : regions_) {
        double p0 = xToPx(g.x1, r), p1 = xToPx(g.x2, r);
        rgb(cr, g.color, g.alpha);
        cairo_rectangle(cr, p0, r.y, p1 - p0, r.h);
        cairo_fill(cr);
    }
    for (const auto& [x, c] : vlines_) {
        double px = std::round(xToPx(x, r)) + 0.5;
        rgb(cr, c, 0.8);
        cairo_set_line_width(cr, 1);
        cairo_move_to(cr, px, r.y);
        cairo_line_to(cr, px, r.y + r.h);
        cairo_stroke(cr);
    }
    for (const auto& t : traces_) drawTrace(cr, r, t);
    cairo_restore(cr);
    setFg(cr, 0.4);
    cairo_set_line_width(cr, 1);
    cairo_rectangle(cr, r.x + 0.5, r.y + 0.5, r.w - 1, r.h - 1);
    cairo_stroke(cr);
    if (legend_) drawLegend(cr, r);
    if (hover_ && !dragging_) drawCursor(cr, r);
}

void Plot::drawLegend(cairo_t* cr, const Rect& r) {
    std::vector<const Trace*> named;
    for (const auto& t : traces_)
        if (!t.name.empty()) named.push_back(&t);
    if (named.empty()) return;
    const size_t maxRows = std::min<size_t>(named.size(), 14);
    double wmax = 0;
    for (size_t i = 0; i < maxRows; i++) {
        cairo_text_extents_t te;
        cairo_text_extents(cr, named[i]->name.c_str(), &te);
        wmax = std::max(wmax, te.x_advance);
    }
    double bw = wmax + 36, bh = 16.0 * double(maxRows) + 8;
    double x = r.x + 8, y = r.y + 8;
    cairo_set_source_rgb(cr, bg_[0], bg_[1], bg_[2]);
    cairo_rectangle(cr, x, y, bw, bh);
    cairo_fill_preserve(cr);
    setFg(cr, 0.3);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
    for (size_t i = 0; i < maxRows; i++) {
        const Trace& t = *named[i];
        double yy = y + 12 + 16.0 * double(i);
        rgb(cr, t.color, t.alpha);
        cairo_set_line_width(cr, 2.5);
        if (t.dashed) {
            double d[] = {4, 2};
            cairo_set_dash(cr, d, 2, 0);
        }
        cairo_move_to(cr, x + 6, yy - 4);
        cairo_line_to(cr, x + 24, yy - 4);
        cairo_stroke(cr);
        cairo_set_dash(cr, nullptr, 0, 0);
        setFg(cr, 0.9);
        cairo_move_to(cr, x + 30, yy);
        cairo_show_text(cr, (i == maxRows - 1 && named.size() > maxRows) ? "..." : t.name.c_str());
    }
}

void Plot::drawCursor(cairo_t* cr, const Rect& r) {
    if (mx_ < r.x || mx_ > r.x + r.w || my_ < r.y || my_ > r.y + r.h) return;
    double x = pxToX(mx_, r);
    setFg(cr, 0.35);
    cairo_set_line_width(cr, 1);
    double d[] = {3, 3};
    cairo_set_dash(cr, d, 2, 0);
    cairo_move_to(cr, std::round(mx_) + 0.5, r.y);
    cairo_line_to(cr, std::round(mx_) + 0.5, r.y + r.h);
    cairo_move_to(cr, r.x, std::round(my_) + 0.5);
    cairo_line_to(cr, r.x + r.w, std::round(my_) + 0.5);
    cairo_stroke(cr);
    cairo_set_dash(cr, nullptr, 0, 0);

    std::vector<std::pair<std::string, uint32_t>> lines;
    char buf[160];
    if (xUnit_ == "Hz")
        std::snprintf(buf, sizeof buf, "%s Hz   %.2f %s", formatFreq(x).c_str(), pxToY(my_, r, false), yUnit_.c_str());
    else
        std::snprintf(buf, sizeof buf, "%.3f %s   %.2f %s", x, xUnit_.c_str(), pxToY(my_, r, false), yUnit_.c_str());
    lines.push_back({buf, 0});
    for (const auto& t : traces_) {
        size_t n = std::min(t.x.size(), t.y.size());
        if (n < 2 || t.name.empty() || lines.size() > 12) continue;
        if (x < t.x.front() || x > t.x[n - 1]) continue;
        size_t i = size_t(std::upper_bound(t.x.begin(), t.x.begin() + long(n), x) - t.x.begin());
        i = std::min(std::max<size_t>(i, 1), n - 1);
        double u = (x - t.x[i - 1]) / (t.x[i] - t.x[i - 1]);
        double y = t.y[i - 1] + u * (t.y[i] - t.y[i - 1]);
        if (!std::isfinite(y)) continue;
        std::snprintf(buf, sizeof buf, "%s: %.2f %s", t.name.c_str(), y, t.rightAxis ? y2Unit_.c_str() : yUnit_.c_str());
        lines.push_back({buf, t.color});
    }
    double wmax = 0;
    for (const auto& l : lines) {
        cairo_text_extents_t te;
        cairo_text_extents(cr, l.first.c_str(), &te);
        wmax = std::max(wmax, te.x_advance);
    }
    double bw = wmax + 26, bh = 15.0 * double(lines.size()) + 8;
    double bx = r.x + r.w - bw - 8, by = r.y + 8;
    cairo_set_source_rgb(cr, bg_[0], bg_[1], bg_[2]);
    cairo_rectangle(cr, bx, by, bw, bh);
    cairo_fill_preserve(cr);
    setFg(cr, 0.3);
    cairo_stroke(cr);
    for (size_t i = 0; i < lines.size(); i++) {
        double yy = by + 15 + 15.0 * double(i);
        if (i > 0) {
            rgb(cr, lines[i].second);
            cairo_rectangle(cr, bx + 6, yy - 8, 9, 9);
            cairo_fill(cr);
        }
        setFg(cr, 0.95);
        cairo_move_to(cr, bx + 20, yy);
        cairo_show_text(cr, lines[i].first.c_str());
    }
}

void Plot::drawColorBar(cairo_t* cr, const Rect& r) {
    double x = r.x + r.w + 12, w = 12;
    for (int i = 0; i < int(r.h); i++) {
        double R, G, B;
        colorMap(1.0 - i / r.h, R, G, B);
        cairo_set_source_rgb(cr, R, G, B);
        cairo_rectangle(cr, x, r.y + i, w, 1.5);
        cairo_fill(cr);
    }
    double step = niceStep(zMax_ - zMin_, 6);
    for (double v = std::ceil(zMin_ / step) * step; v <= zMax_ + 1e-9; v += step) {
        double py = r.y + r.h - (v - zMin_) / (zMax_ - zMin_) * r.h;
        setFg(cr, 0.85);
        char b[16];
        std::snprintf(b, sizeof b, "%.0f", v);
        cairo_move_to(cr, x + w + 4, py + 4);
        cairo_show_text(cr, b);
    }
}

void Plot::drawHeat(cairo_t* cr, const Rect& r) {
    if (heatImg_ && heat_.x.size() >= 1 && heat_.y.size() >= 2) {
        cairo_save(cr);
        cairo_rectangle(cr, r.x, r.y, r.w, r.h);
        cairo_clip(cr);
        int cols = int(heat_.x.size()), rows = int(heat_.y.size());
        double x0 = xToPx(heat_.x.front(), r), x1 = xToPx(heat_.x.back(), r);
        double sx = cols > 1 ? (x1 - x0) / (cols - 1) : r.w;
        double yTop = yToPx(heat_.y.back(), r, false), yBot = yToPx(heat_.y.front(), r, false);
        double sy = (yBot - yTop) / (rows - 1);
        cairo_translate(cr, x0 - 0.5 * sx, yTop - 0.5 * sy);
        cairo_scale(cr, sx, sy);
        cairo_set_source_surface(cr, heatImg_, 0, 0);
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
        cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
        cairo_paint(cr);
        cairo_restore(cr);
    }
    drawXAxis(cr, r, false);
    drawYAxis(cr, r, vy0_, vy1_, "Hz", false, false);
    setFg(cr, 0.4);
    cairo_set_line_width(cr, 1);
    cairo_rectangle(cr, r.x + 0.5, r.y + 0.5, r.w - 1, r.h - 1);
    cairo_stroke(cr);
    drawColorBar(cr, r);
    if (hover_ && !dragging_ && mx_ >= r.x && mx_ <= r.x + r.w && my_ >= r.y && my_ <= r.y + r.h) {
        double t = pxToX(mx_, r), f = pxToY(my_, r, false);
        double z = NAN;
        if (heat_.x.size() > 1 && heat_.y.size() > 1) {
            double ci = (t - heat_.x.front()) / (heat_.x.back() - heat_.x.front()) * double(heat_.x.size() - 1);
            double ri = std::log(f / heat_.y.front()) / std::log(heat_.y.back() / heat_.y.front()) * double(heat_.y.size() - 1);
            long c = std::lround(ci), ro = std::lround(ri);
            if (c >= 0 && ro >= 0 && size_t(c) < heat_.x.size() && size_t(ro) < heat_.y.size())
                z = heat_.z[size_t(c) * heat_.y.size() + size_t(ro)];
        }
        char b[96];
        std::snprintf(b, sizeof b, "%.1f %s  %s Hz  %.1f dB", t, xUnit_.c_str(), formatFreq(f).c_str(), z);
        cairo_text_extents_t te;
        cairo_text_extents(cr, b, &te);
        cairo_set_source_rgb(cr, bg_[0], bg_[1], bg_[2]);
        cairo_rectangle(cr, r.x + r.w - te.x_advance - 16, r.y + 6, te.x_advance + 10, 18);
        cairo_fill(cr);
        setFg(cr, 0.95);
        cairo_move_to(cr, r.x + r.w - te.x_advance - 11, r.y + 19);
        cairo_show_text(cr, b);
    }
}

void Plot::drawWaterfall(cairo_t* cr, const Rect& r) {
    const size_t ns = wf_.z.size();
    if (ns == 0) return;
    const double fw = r.w * 0.78, fh = r.h * 0.72;
    auto sliceRect = [&](size_t k) {
        double d = ns > 1 ? double(k) / double(ns - 1) : 0;
        return Rect{r.x + d * (r.w - fw), r.y + (r.h - fh) - d * (r.h - fh), fw, fh};
    };
    Rect front = sliceRect(0);
    drawXAxis(cr, front, true);
    drawYAxis(cr, front, vy0_, vy1_, yUnit_, false, true);
    // Time labels along the depth axis.
    setFg(cr, 0.85);
    for (size_t k = 0; k < ns; k += std::max<size_t>(1, ns / 6)) {
        Rect s = sliceRect(k);
        char b[32];
        std::snprintf(b, sizeof b, "%.0f ms", wf_.t[k]);
        cairo_move_to(cr, s.x + s.w + 4, s.y + s.h + 4);
        cairo_show_text(cr, b);
    }
    cairo_save(cr);
    cairo_rectangle(cr, r.x, r.y, r.w + 60, r.h);
    cairo_clip(cr);
    for (size_t kk = ns; kk-- > 0;) {
        Rect s = sliceRect(kk);
        const auto& z = wf_.z[kk];
        size_t n = std::min(z.size(), wf_.f.size());
        if (n < 2) continue;
        // Visible part of the slice; clip the curve to the slice's x range.
        bool started = false;
        double firstPx = 0, lastPx = 0;
        cairo_new_path(cr);
        for (size_t i = 0; i < n; i++) {
            double f = wf_.f[i];
            if (f < vx0_ || f > vx1_) continue;
            double px = xToPx(f, s);
            double py = std::min(yToPx(std::max(z[i], vy0_), s, false), s.y + s.h);
            py = std::max(py, s.y - (r.h - fh));
            if (!started) {
                cairo_move_to(cr, px, s.y + s.h);
                firstPx = px;
                started = true;
            }
            cairo_line_to(cr, px, py);
            lastPx = px;
        }
        if (!started) continue;
        cairo_line_to(cr, lastPx, s.y + s.h);
        cairo_line_to(cr, firstPx, s.y + s.h);
        cairo_close_path(cr);
        cairo_set_source_rgb(cr, bg_[0], bg_[1], bg_[2]);
        cairo_fill_preserve(cr);
        // Front slice red, later slices fading to blue (readable on light and dark themes).
        double u = double(kk) / double(std::max<size_t>(1, ns - 1));
        cairo_set_source_rgb(cr, (0xd6 + (0x19 - 0xd6) * u) / 255.0, (0x33 + (0x71 - 0x33) * u) / 255.0,
                             (0x6c + (0xc2 - 0x6c) * u) / 255.0);
        cairo_set_line_width(cr, 1.2);
        cairo_stroke(cr);
    }
    cairo_restore(cr);
}

gboolean Plot::onDraw(GtkWidget* w, cairo_t* cr, gpointer self) {
    static_cast<Plot*>(self)->draw(cr, gtk_widget_get_allocated_width(w), gtk_widget_get_allocated_height(w));
    return TRUE;
}

void Plot::zoomX(double factor, double aroundPx, const Rect& r) {
    double c = pxToX(aroundPx, r);
    if (xs_ == Scale::Log) {
        double lc = std::log(c);
        vx0_ = std::exp(lc + (std::log(vx0_) - lc) * factor);
        vx1_ = std::exp(lc + (std::log(vx1_) - lc) * factor);
    } else {
        vx0_ = c + (vx0_ - c) * factor;
        vx1_ = c + (vx1_ - c) * factor;
    }
    zoomed_ = true;
}

void Plot::zoomY(double factor, double aroundPy, const Rect& r) {
    if (mode_ == Mode::Heat) {
        double c = std::log(pxToY(aroundPy, r, false));
        vy0_ = std::exp(c + (std::log(vy0_) - c) * factor);
        vy1_ = std::exp(c + (std::log(vy1_) - c) * factor);
    } else {
        double c = pxToY(aroundPy, r, false);
        vy0_ = c + (vy0_ - c) * factor;
        vy1_ = c + (vy1_ - c) * factor;
        if (y2_) {
            double c2 = pxToY(aroundPy, r, true);
            vy20_ = c2 + (vy20_ - c2) * factor;
            vy21_ = c2 + (vy21_ - c2) * factor;
        }
    }
    zoomed_ = true;
}

gboolean Plot::onScroll(GtkWidget*, GdkEventScroll* e, gpointer self) {
    auto* p = static_cast<Plot*>(self);
    Rect r = p->plotRect(p->lastW_, p->lastH_);
    double dir = 0;
    if (e->direction == GDK_SCROLL_UP) dir = -1;
    if (e->direction == GDK_SCROLL_DOWN) dir = 1;
    if (e->direction == GDK_SCROLL_SMOOTH) dir = e->delta_y;
    if (dir == 0) return FALSE;
    double factor = std::pow(1.2, dir);
    if (e->state & GDK_CONTROL_MASK)
        p->zoomY(factor, e->y, r);
    else if (e->state & GDK_SHIFT_MASK) {
        double d = (p->vy1_ - p->vy0_) * 0.1 * dir;
        if (p->mode_ != Mode::Heat) {
            p->vy0_ += d;
            p->vy1_ += d;
            p->zoomed_ = true;
        }
    } else
        p->zoomX(factor, e->x, r);
    p->redraw();
    return TRUE;
}

gboolean Plot::onPress(GtkWidget* w, GdkEventButton* e, gpointer self) {
    auto* p = static_cast<Plot*>(self);
    gtk_widget_grab_focus(w);
    if (e->type == GDK_2BUTTON_PRESS && e->button == 1) {
        p->resetView();
        return TRUE;
    }
    if (e->type != GDK_BUTTON_PRESS) return FALSE;
    p->dragging_ = true;
    p->moved_ = false;
    p->boxZoom_ = e->button == 3;
    p->dx0_ = p->mx_ = e->x;
    p->dy0_ = p->my_ = e->y;
    p->dragVx0_ = p->vx0_;
    p->dragVx1_ = p->vx1_;
    p->dragVy0_ = p->vy0_;
    p->dragVy1_ = p->vy1_;
    p->dragVy20_ = p->vy20_;
    p->dragVy21_ = p->vy21_;
    return TRUE;
}

gboolean Plot::onRelease(GtkWidget*, GdkEventButton* e, gpointer self) {
    auto* p = static_cast<Plot*>(self);
    if (!p->dragging_) return FALSE;
    Rect r = p->plotRect(p->lastW_, p->lastH_);
    if (p->boxZoom_ && p->moved_ && std::fabs(e->x - p->dx0_) > 5) {
        double a = p->pxToX(std::min(e->x, p->dx0_), r), b = p->pxToX(std::max(e->x, p->dx0_), r);
        p->vx0_ = a;
        p->vx1_ = b;
        if (std::fabs(e->y - p->dy0_) > 5) {
            double y0 = p->pxToY(std::max(e->y, p->dy0_), r, false), y1 = p->pxToY(std::min(e->y, p->dy0_), r, false);
            double y20 = p->pxToY(std::max(e->y, p->dy0_), r, true), y21 = p->pxToY(std::min(e->y, p->dy0_), r, true);
            p->vy0_ = y0;
            p->vy1_ = y1;
            p->vy20_ = y20;
            p->vy21_ = y21;
        }
        p->zoomed_ = true;
    } else if (!p->moved_ && e->button == 1 && p->onClick) {
        p->onClick(p->pxToX(e->x, r));
    }
    p->dragging_ = false;
    p->boxZoom_ = false;
    p->redraw();
    return TRUE;
}

gboolean Plot::onMotion(GtkWidget*, GdkEventMotion* e, gpointer self) {
    auto* p = static_cast<Plot*>(self);
    p->mx_ = e->x;
    p->my_ = e->y;
    p->hover_ = true;
    if (p->dragging_) {
        if (std::fabs(e->x - p->dx0_) + std::fabs(e->y - p->dy0_) > 3) p->moved_ = true;
        if (!p->boxZoom_ && p->moved_) {
            Rect r = p->plotRect(p->lastW_, p->lastH_);
            double fx = (e->x - p->dx0_) / r.w, fy = (e->y - p->dy0_) / r.h;
            if (p->xs_ == Scale::Log) {
                double k = std::exp(-fx * std::log(p->dragVx1_ / p->dragVx0_));
                p->vx0_ = p->dragVx0_ * k;
                p->vx1_ = p->dragVx1_ * k;
            } else {
                double d = -fx * (p->dragVx1_ - p->dragVx0_);
                p->vx0_ = p->dragVx0_ + d;
                p->vx1_ = p->dragVx1_ + d;
            }
            if (p->mode_ == Mode::Heat) {
                double k = std::exp(fy * std::log(p->dragVy1_ / p->dragVy0_));
                p->vy0_ = p->dragVy0_ * k;
                p->vy1_ = p->dragVy1_ * k;
            } else {
                double d = fy * (p->dragVy1_ - p->dragVy0_);
                p->vy0_ = p->dragVy0_ + d;
                p->vy1_ = p->dragVy1_ + d;
                double d2 = fy * (p->dragVy21_ - p->dragVy20_);
                p->vy20_ = p->dragVy20_ + d2;
                p->vy21_ = p->dragVy21_ + d2;
            }
            p->zoomed_ = true;
        }
    }
    p->redraw();
    return TRUE;
}

gboolean Plot::onLeave(GtkWidget*, GdkEventCrossing*, gpointer self) {
    auto* p = static_cast<Plot*>(self);
    p->hover_ = false;
    p->redraw();
    return FALSE;
}

bool Plot::renderPng(const std::string& path, int w, int h) {
    cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
    cairo_t* cr = cairo_create(s);
    draw(cr, w, h);
    cairo_destroy(cr);
    bool ok = cairo_surface_write_to_png(s, path.c_str()) == CAIRO_STATUS_SUCCESS;
    cairo_surface_destroy(s);
    return ok;
}

}  // namespace eqmgui
