#ifndef WINDOW_LAYOUT_HPP
#define WINDOW_LAYOUT_HPP

#include <QMainWindow>
#include <QSettings>

class WindowLayout
{
public:
    enum class Workspace {
        LevelDesign,
        Terrain,
        Quests,
        Scripting,
        ClassicCK
    };

    static void applyDefaultLayout(QMainWindow* window);
    static void applyWorkspace(QMainWindow* window, Workspace workspace);
    static void saveLayout(QMainWindow* window, QSettings& settings);
    static void restoreLayout(QMainWindow* window, QSettings& settings);
};

#endif // WINDOW_LAYOUT_HPP
