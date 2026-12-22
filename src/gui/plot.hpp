// Graph widget drawn with cairo: line/bar traces on linear or log axes with an optional right axis,
// heat maps (spectrogram) and 3D waterfalls. Scroll zooms (Ctrl: vertical), left drag pans, right
// drag zooms to a box, double click resets. Long traces are min/max decimated per pixel column.
#pragma once

#include <gtk/gtk.h>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace eqmgui {

enum class Scale { Linear, Log };
enum class TraceStyle { Line, Bars, Points };

struct Trace {
    std::string name;
    std::vector<double> x, y;
    uint32_t color = 0x1f77b4;
    double width = 1.5;
    bool dashed = false;
    bool rightAxis = false;
    TraceStyle style = TraceStyle::Line;
    double alpha = 1.0;
};

struct Region {
    double x1, x2;
    uint32_t color;
    double alpha = 0.12;
};

struct HeatMap {
    std::vector<double> x;   // uniform (linear) column positions
    std::vector<double> y;   // uniform on the y scale (log for frequency)
    std::vector<float> z;    // [col * y.size() + row]
};

struct Waterfall3D {
    std::vector<double> f;
    std::vector<double> t;              // slice times (ms)
    std::vector<std::vector<double>> z; // [slice][f]
};

class Plot {
public:
    Plot();
    ~Plot();
    Plot(const Plot&) = delete;
    Plot& operator=(const Plot&) = delete;
    GtkWidget* widget() const { return area_; }

    void setX(Scale s, double min, double max, const std::string& unit);
    void setY(double min, double max, const std::string& unit);
    void setY2(bool on, double min = 0, double max = 1, const std::string& unit = "");
    void setTraces(std::vector<Trace> t);
    void setRegions(std::vector<Region> r);
    void setVLines(std::vector<std::pair<double, uint32_t>> lines);
    void setHeatMap(HeatMap h);        // switches to heat map mode (y = log frequency)
    void setWaterfall(Waterfall3D w);  // switches to waterfall mode
    void setMessage(const std::string& m);  // shown when there is nothing to plot
    void setLegend(bool on) { legend_ = on; }
    void setZRange(double zMin, double zMax);  // colour range of heat maps / waterfalls
    void clear();
    void resetView();
    // Keep the user's zoom when the data is updated. Ranges given to setX/setY are the "home" view.
    void setKeepView(bool k) { keepView_ = k; }
    void redraw();
    bool hasData() const;
    bool renderPng(const std::string& path, int w, int h);
    std::function<void(double)> onClick;  // x value of a click (without dragging)

private:
    enum class Mode { Traces, Heat, Waterfall };
    struct Rect {
        double x, y, w, h;
    };
    void draw(cairo_t* cr, int w, int h);
    void drawTraces(cairo_t* cr, const Rect& r);
    void drawTrace(cairo_t* cr, const Rect& r, const Trace& t);
    void drawHeat(cairo_t* cr, const Rect& r);
    void drawWaterfall(cairo_t* cr, const Rect& r);
    void drawXAxis(cairo_t* cr, const Rect& r, bool grid, bool labels = true);
    void drawYAxis(cairo_t* cr, const Rect& r, double y0, double y1, const std::string& unit, bool right, bool grid);
    void drawLegend(cairo_t* cr, const Rect& r);
    void drawCursor(cairo_t* cr, const Rect& r);
    void drawColorBar(cairo_t* cr, const Rect& r);
    Rect plotRect(int w, int h) const;
    double xToPx(double x, const Rect& r) const;
    double pxToX(double px, const Rect& r) const;
    double yToPx(double y, const Rect& r, bool right) const;
    double pxToY(double py, const Rect& r, bool right) const;
    void themeColors();
    void setFg(cairo_t* cr, double alpha) const;
    void zoomX(double factor, double aroundPx, const Rect& r);
    void zoomY(double factor, double aroundPy, const Rect& r);
    void buildHeatImage();

    static gboolean onDraw(GtkWidget* w, cairo_t* cr, gpointer self);
    static gboolean onScroll(GtkWidget* w, GdkEventScroll* e, gpointer self);
    static gboolean onPress(GtkWidget* w, GdkEventButton* e, gpointer self);
    static gboolean onRelease(GtkWidget* w, GdkEventButton* e, gpointer self);
    static gboolean onMotion(GtkWidget* w, GdkEventMotion* e, gpointer self);
    static gboolean onLeave(GtkWidget* w, GdkEventCrossing* e, gpointer self);

    GtkWidget* area_;
    Mode mode_ = Mode::Traces;
    Scale xs_ = Scale::Log;
    double hx0_ = 20, hx1_ = 20000, hy0_ = 0, hy1_ = 100, hy20_ = 0, hy21_ = 1;  // home view
    double vx0_ = 20, vx1_ = 20000, vy0_ = 0, vy1_ = 100, vy20_ = 0, vy21_ = 1;  // current view
    bool y2_ = false;
    bool zoomed_ = false, keepView_ = true, legend_ = true;
    std::string xUnit_, yUnit_, y2Unit_, message_;
    std::vector<Trace> traces_;
    std::vector<Region> regions_;
    std::vector<std::pair<double, uint32_t>> vlines_;
    HeatMap heat_;
    cairo_surface_t* heatImg_ = nullptr;
    Waterfall3D wf_;
    double zMin_ = -60, zMax_ = 0;
    bool hover_ = false, dragging_ = false, boxZoom_ = false, moved_ = false;
    double mx_ = 0, my_ = 0, dx0_ = 0, dy0_ = 0;
    double dragVx0_ = 0, dragVx1_ = 0, dragVy0_ = 0, dragVy1_ = 0, dragVy20_ = 0, dragVy21_ = 0;
    int lastW_ = 600, lastH_ = 400;
    double fg_[3] = {0, 0, 0}, bg_[3] = {1, 1, 1};
};

// Colour map for heat maps and waterfalls (t in 0..1).
void colorMap(double t, double& r, double& g, double& b);
std::string formatFreq(double f);
std::string formatAxis(double v, const std::string& unit, double step);

}  // namespace eqmgui
