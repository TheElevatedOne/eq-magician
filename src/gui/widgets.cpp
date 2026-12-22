#include "widgets.hpp"

#include <cstdio>

namespace eqmgui {

namespace {

struct Callback {
    std::function<void()> f;
};

}  // namespace

void connect(gpointer obj, const char* signal, std::function<void()> cb) {
    auto* c = new Callback{std::move(cb)};
    g_signal_connect_data(
        obj, signal, G_CALLBACK(+[](GtkWidget*, gpointer d) { static_cast<Callback*>(d)->f(); }), c,
        [](gpointer d, GClosure*) { delete static_cast<Callback*>(d); }, GConnectFlags(0));
}

void onClicked(GtkWidget* w, std::function<void()> cb) { connect(w, "clicked", std::move(cb)); }

void onChanged(GtkWidget* w, std::function<void()> cb) {
    if (GTK_IS_SPIN_BUTTON(w))
        connect(w, "value-changed", std::move(cb));
    else
        connect(w, "changed", std::move(cb));
}

void onToggled(GtkWidget* w, std::function<void()> cb) { connect(w, "toggled", std::move(cb)); }

GtkWidget* vbox(int spacing, int border) {
    GtkWidget* b = gtk_box_new(GTK_ORIENTATION_VERTICAL, spacing);
    if (border) gtk_container_set_border_width(GTK_CONTAINER(b), guint(border));
    return b;
}

GtkWidget* hbox(int spacing) { return gtk_box_new(GTK_ORIENTATION_HORIZONTAL, spacing); }

GtkWidget* label(const std::string& text, bool dim) {
    GtkWidget* l = gtk_label_new(text.c_str());
    gtk_widget_set_halign(l, GTK_ALIGN_START);
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    if (dim) gtk_style_context_add_class(gtk_widget_get_style_context(l), "dim-label");
    return l;
}

GtkWidget* heading(const std::string& text) {
    GtkWidget* l = label(text);
    gtk_style_context_add_class(gtk_widget_get_style_context(l), "eqm-heading");
    return l;
}

GtkWidget* button(const std::string& text, std::function<void()> cb) {
    GtkWidget* b = gtk_button_new_with_mnemonic(text.c_str());
    onClicked(b, std::move(cb));
    return b;
}

GtkWidget* iconButton(const char* icon, const std::string& tooltip, std::function<void()> cb) {
    GtkWidget* b = gtk_button_new_from_icon_name(icon, GTK_ICON_SIZE_BUTTON);
    gtk_widget_set_tooltip_text(b, tooltip.c_str());
    onClicked(b, std::move(cb));
    return b;
}

GtkWidget* spin(double min, double max, double step, double value, int digits) {
    GtkWidget* s = gtk_spin_button_new_with_range(min, max, step);
    gtk_spin_button_set_digits(GTK_SPIN_BUTTON(s), guint(digits));
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(s), value);
    gtk_entry_set_width_chars(GTK_ENTRY(s), 8);
    return s;
}

double spinValue(GtkWidget* w) { return gtk_spin_button_get_value(GTK_SPIN_BUTTON(w)); }

void setSpin(GtkWidget* w, double v) { gtk_spin_button_set_value(GTK_SPIN_BUTTON(w), v); }

GtkWidget* combo(const std::vector<std::string>& items, int active) {
    GtkWidget* c = gtk_combo_box_text_new();
    for (const auto& i : items) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(c), i.c_str());
    gtk_combo_box_set_active(GTK_COMBO_BOX(c), active);
    return c;
}

GtkWidget* comboIds(const std::vector<std::pair<std::string, std::string>>& idLabel, const std::string& active) {
    GtkWidget* c = gtk_combo_box_text_new();
    for (const auto& [id, l] : idLabel) gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(c), id.c_str(), l.c_str());
    if (!gtk_combo_box_set_active_id(GTK_COMBO_BOX(c), active.c_str())) gtk_combo_box_set_active(GTK_COMBO_BOX(c), 0);
    return c;
}

int comboIndex(GtkWidget* w) { return gtk_combo_box_get_active(GTK_COMBO_BOX(w)); }

std::string comboId(GtkWidget* w) {
    const char* id = gtk_combo_box_get_active_id(GTK_COMBO_BOX(w));
    return id ? id : "";
}

std::string comboText(GtkWidget* w) {
    gchar* t = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(w));
    std::string s = t ? t : "";
    g_free(t);
    return s;
}

void comboSet(GtkWidget* w, const std::vector<std::string>& items, int active) {
    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(w));
    for (const auto& i : items) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(w), i.c_str());
    gtk_combo_box_set_active(GTK_COMBO_BOX(w), active);
}

GtkWidget* check(const std::string& text, bool active) {
    GtkWidget* c = gtk_check_button_new_with_mnemonic(text.c_str());
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(c), active);
    return c;
}

bool checked(GtkWidget* w) { return gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(w)); }

GtkWidget* entry(const std::string& text) {
    GtkWidget* e = gtk_entry_new();
    gtk_entry_set_text(GTK_ENTRY(e), text.c_str());
    return e;
}

std::string entryText(GtkWidget* w) { return gtk_entry_get_text(GTK_ENTRY(w)); }

GtkWidget* grid() {
    GtkWidget* g = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(g), 6);
    gtk_grid_set_column_spacing(GTK_GRID(g), 10);
    return g;
}

void gridRow(GtkWidget* g, int row, const std::string& text, GtkWidget* w, GtkWidget* extra) {
    GtkWidget* l = label(text);
    gtk_grid_attach(GTK_GRID(g), l, 0, row, 1, 1);
    gtk_widget_set_hexpand(w, TRUE);
    gtk_grid_attach(GTK_GRID(g), w, 1, row, extra ? 1 : 2, 1);
    if (extra) gtk_grid_attach(GTK_GRID(g), extra, 2, row, 1, 1);
}

GtkWidget* frame(const std::string& title, GtkWidget* child) {
    GtkWidget* f = gtk_frame_new(title.c_str());
    gtk_container_set_border_width(GTK_CONTAINER(child), 8);
    gtk_container_add(GTK_CONTAINER(f), child);
    return f;
}

GtkWidget* scrolled(GtkWidget* child, int minHeight) {
    GtkWidget* s = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(s), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    if (minHeight) gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(s), minHeight);
    gtk_container_add(GTK_CONTAINER(s), child);
    return s;
}

extern bool gOffscreen;

GtkWidget* toolWindow(GtkWindow* parent, const std::string& title, int w, int h) {
    if (gOffscreen) {
        // Screenshot mode: render without mapping anything on screen.
        GtkWidget* win = gtk_offscreen_window_new();
        gtk_window_set_title(GTK_WINDOW(win), title.c_str());
        gtk_widget_set_size_request(win, w, h);
        return win;
    }
    GtkWidget* win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(win), title.c_str());
    gtk_window_set_default_size(GTK_WINDOW(win), w, h);
    if (parent) gtk_window_set_transient_for(GTK_WINDOW(win), parent);
    gtk_window_set_icon_name(GTK_WINDOW(win), "eq-magician");
    return win;
}

TestHooks& testHooks() {
    static TestHooks h;
    return h;
}

namespace {

void addFilters(GtkFileChooser* fc, const std::vector<FileFilter>& filters) {
    for (const auto& f : filters) {
        GtkFileFilter* ff = gtk_file_filter_new();
        gtk_file_filter_set_name(ff, f.name.c_str());
        for (const auto& p : f.patterns) gtk_file_filter_add_pattern(ff, p.c_str());
        gtk_file_chooser_add_filter(fc, ff);
    }
    GtkFileFilter* all = gtk_file_filter_new();
    gtk_file_filter_set_name(all, "All files");
    gtk_file_filter_add_pattern(all, "*");
    gtk_file_chooser_add_filter(fc, all);
}

}  // namespace

std::string chooseFile(GtkWindow* parent, bool save, const std::string& title, const std::vector<FileFilter>& filters,
                       const std::string& suggested, std::string& lastDir) {
    auto& th = testHooks();
    if (th.active) {
        if (save) return th.saveDir + "/" + (suggested.empty() ? "file" : suggested);
        if (th.openQueue.empty()) return "";
        std::string p = th.openQueue.front();
        th.openQueue.erase(th.openQueue.begin());
        return p;
    }
    GtkFileChooserNative* d = gtk_file_chooser_native_new(title.c_str(), parent,
                                                          save ? GTK_FILE_CHOOSER_ACTION_SAVE : GTK_FILE_CHOOSER_ACTION_OPEN,
                                                          save ? "_Save" : "_Open", "_Cancel");
    GtkFileChooser* fc = GTK_FILE_CHOOSER(d);
    addFilters(fc, filters);
    if (!lastDir.empty()) gtk_file_chooser_set_current_folder(fc, lastDir.c_str());
    if (save) {
        gtk_file_chooser_set_do_overwrite_confirmation(fc, TRUE);
        if (!suggested.empty()) gtk_file_chooser_set_current_name(fc, suggested.c_str());
    }
    std::string out;
    if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(d)) == GTK_RESPONSE_ACCEPT) {
        gchar* f = gtk_file_chooser_get_filename(fc);
        if (f) out = f;
        g_free(f);
        gchar* dir = gtk_file_chooser_get_current_folder(fc);
        if (dir) lastDir = dir;
        g_free(dir);
    }
    g_object_unref(d);
    return out;
}

std::vector<std::string> chooseFiles(GtkWindow* parent, const std::string& title, const std::vector<FileFilter>& filters,
                                     std::string& lastDir) {
    auto& th = testHooks();
    if (th.active) {
        std::vector<std::string> out = th.openQueue;
        th.openQueue.clear();
        return out;
    }
    GtkFileChooserNative* d =
        gtk_file_chooser_native_new(title.c_str(), parent, GTK_FILE_CHOOSER_ACTION_OPEN, "_Open", "_Cancel");
    GtkFileChooser* fc = GTK_FILE_CHOOSER(d);
    gtk_file_chooser_set_select_multiple(fc, TRUE);
    addFilters(fc, filters);
    if (!lastDir.empty()) gtk_file_chooser_set_current_folder(fc, lastDir.c_str());
    std::vector<std::string> out;
    if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(d)) == GTK_RESPONSE_ACCEPT) {
        GSList* list = gtk_file_chooser_get_filenames(fc);
        for (GSList* l = list; l; l = l->next) {
            out.push_back(static_cast<char*>(l->data));
            g_free(l->data);
        }
        g_slist_free(list);
        gchar* dir = gtk_file_chooser_get_current_folder(fc);
        if (dir) lastDir = dir;
        g_free(dir);
    }
    g_object_unref(d);
    return out;
}

void errorDialog(GtkWindow* parent, const std::string& msg) {
    if (testHooks().active) {
        testHooks().messages.push_back("error: " + msg);
        testHooks().errors++;
        std::fprintf(stderr, "  [error dialog] %s\n", msg.c_str());
        return;
    }
    GtkWidget* d = gtk_message_dialog_new(parent, GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE, "%s", msg.c_str());
    gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);
}

void infoDialog(GtkWindow* parent, const std::string& msg) {
    if (testHooks().active) {
        testHooks().messages.push_back("info: " + msg);
        return;
    }
    GtkWidget* d = gtk_message_dialog_new(parent, GTK_DIALOG_MODAL, GTK_MESSAGE_INFO, GTK_BUTTONS_CLOSE, "%s", msg.c_str());
    gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);
}

bool confirm(GtkWindow* parent, const std::string& msg) {
    if (testHooks().active) return true;
    GtkWidget* d =
        gtk_message_dialog_new(parent, GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION, GTK_BUTTONS_OK_CANCEL, "%s", msg.c_str());
    bool ok = gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_OK;
    gtk_widget_destroy(d);
    return ok;
}

bool askText(GtkWindow* parent, const std::string& title, const std::string& prompt, std::string& value, bool multiline) {
    if (testHooks().active) {
        value += multiline ? " (notes from the self test)" : " (renamed)";
        return true;
    }
    GtkWidget* d = gtk_dialog_new_with_buttons(title.c_str(), parent, GTK_DIALOG_MODAL, "_Cancel", GTK_RESPONSE_CANCEL,
                                               "_OK", GTK_RESPONSE_OK, nullptr);
    gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_OK);
    GtkWidget* box = gtk_dialog_get_content_area(GTK_DIALOG(d));
    gtk_container_set_border_width(GTK_CONTAINER(box), 10);
    gtk_box_set_spacing(GTK_BOX(box), 6);
    gtk_box_pack_start(GTK_BOX(box), label(prompt), FALSE, FALSE, 0);
    GtkWidget* e;
    GtkTextBuffer* buf = nullptr;
    if (multiline) {
        e = gtk_text_view_new();
        buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(e));
        gtk_text_buffer_set_text(buf, value.c_str(), -1);
        gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(e), GTK_WRAP_WORD);
        gtk_box_pack_start(GTK_BOX(box), scrolled(e, 160), TRUE, TRUE, 0);
        gtk_window_set_default_size(GTK_WINDOW(d), 420, 260);
    } else {
        e = entry(value);
        gtk_entry_set_activates_default(GTK_ENTRY(e), TRUE);
        gtk_entry_set_width_chars(GTK_ENTRY(e), 40);
        gtk_box_pack_start(GTK_BOX(box), e, FALSE, FALSE, 0);
    }
    gtk_widget_show_all(d);
    bool ok = gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_OK;
    if (ok) {
        if (buf) {
            GtkTextIter a, b;
            gtk_text_buffer_get_bounds(buf, &a, &b);
            gchar* t = gtk_text_buffer_get_text(buf, &a, &b, FALSE);
            value = t;
            g_free(t);
        } else {
            value = entryText(e);
        }
    }
    gtk_widget_destroy(d);
    return ok;
}

void addCss() {
    // Square corners everywhere; colours come from the GTK theme.
    static const char* css = R"(
        * { border-radius: 0; }
        .eqm-heading { font-weight: bold; margin-top: 4px; }
        .eqm-big { font-size: 260%; font-weight: bold; font-feature-settings: "tnum"; }
        .eqm-mid { font-size: 130%; font-feature-settings: "tnum"; }
        .eqm-mono { font-family: monospace; }
        .eqm-toolbar button { padding: 4px 8px; }
        .eqm-swatch { min-width: 14px; min-height: 14px; padding: 0; }
    )";
    GtkCssProvider* p = gtk_css_provider_new();
    gtk_css_provider_load_from_data(p, css, -1, nullptr);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(p),
                                              GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(p);
}

std::string fmtNum(double v, int decimals) {
    char b[64];
    std::snprintf(b, sizeof b, "%.*f", decimals, v);
    return b;
}

}  // namespace eqmgui
