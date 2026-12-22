// Small GTK helpers shared by the windows.
#pragma once

#include <gtk/gtk.h>

#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace eqmgui {

// Connect a std::function to a signal without arguments of interest.
void connect(gpointer obj, const char* signal, std::function<void()> cb);
void onClicked(GtkWidget* w, std::function<void()> cb);
void onChanged(GtkWidget* w, std::function<void()> cb);  // combo "changed", spin "value-changed", entry "changed"
void onToggled(GtkWidget* w, std::function<void()> cb);

GtkWidget* vbox(int spacing, int border = 0);
GtkWidget* hbox(int spacing);
GtkWidget* label(const std::string& text, bool dim = false);
GtkWidget* heading(const std::string& text);
GtkWidget* button(const std::string& text, std::function<void()> cb);
GtkWidget* iconButton(const char* icon, const std::string& tooltip, std::function<void()> cb);
GtkWidget* spin(double min, double max, double step, double value, int digits);
double spinValue(GtkWidget* w);
void setSpin(GtkWidget* w, double v);
GtkWidget* combo(const std::vector<std::string>& items, int active = 0);
GtkWidget* comboIds(const std::vector<std::pair<std::string, std::string>>& idLabel, const std::string& active);
int comboIndex(GtkWidget* w);
std::string comboId(GtkWidget* w);
std::string comboText(GtkWidget* w);
void comboSet(GtkWidget* w, const std::vector<std::string>& items, int active);
GtkWidget* check(const std::string& text, bool active);
bool checked(GtkWidget* w);
GtkWidget* entry(const std::string& text);
std::string entryText(GtkWidget* w);
GtkWidget* grid();
void gridRow(GtkWidget* grid, int row, const std::string& text, GtkWidget* w, GtkWidget* extra = nullptr);
GtkWidget* frame(const std::string& title, GtkWidget* child);
GtkWidget* scrolled(GtkWidget* child, int minHeight = 0);

// A plain top level window (decorations come from the window manager).
GtkWidget* toolWindow(GtkWindow* parent, const std::string& title, int w, int h);

struct FileFilter {
    std::string name;
    std::vector<std::string> patterns;
};
// Empty string = cancelled. lastDir is updated.
std::string chooseFile(GtkWindow* parent, bool save, const std::string& title, const std::vector<FileFilter>& filters,
                       const std::string& suggested, std::string& lastDir);
std::vector<std::string> chooseFiles(GtkWindow* parent, const std::string& title, const std::vector<FileFilter>& filters,
                                     std::string& lastDir);
void errorDialog(GtkWindow* parent, const std::string& msg);
void infoDialog(GtkWindow* parent, const std::string& msg);
bool confirm(GtkWindow* parent, const std::string& msg);
bool askText(GtkWindow* parent, const std::string& title, const std::string& prompt, std::string& value, bool multiline = false);

// Self test: file choosers answer from here and message boxes do not block.
struct TestHooks {
    bool active = false;
    std::string saveDir;                  // save dialogs return saveDir/<suggested name>
    std::vector<std::string> openQueue;   // open dialogs pop paths from the front
    std::vector<std::string> messages;    // error/info texts that would have been shown
    int errors = 0;
};
TestHooks& testHooks();

void addCss();
std::string fmtNum(double v, int decimals);

}  // namespace eqmgui
