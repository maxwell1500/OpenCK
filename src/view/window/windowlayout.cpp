#include "windowlayout.hpp"

#include <DockManager.h>

#include "../../libs/files/log/logger.hpp"

namespace {

/// Places @p dock in @p area, but only when the dock is not docked anywhere yet
/// (newly created, floating or closed). Re-adding a dock that already sits in an
/// area tears its dock area down and rebuilds it, which is both wasteful and a
/// source of teardown instability, so a dock with a home keeps it.
void placeIfUnplaced(ads::CDockManager* manager, const QString& name,
                     ads::DockWidgetArea area, bool visible)
{
    ads::CDockWidget* dock = manager->findDockWidget(name);
    if (!dock)
        return;

    if (!dock->dockAreaWidget())
        manager->addDockWidget(area, dock);
    if (visible)
        dock->toggleView(true);
    else
        dock->toggleView(false);
}

void placeTabIfUnplaced(ads::CDockManager* manager, const QString& name,
                        const QString& targetDockName, ads::DockWidgetArea fallbackArea,
                        bool visible)
{
    ads::CDockWidget* dock = manager->findDockWidget(name);
    if (!dock)
        return;

    if (!dock->dockAreaWidget())
    {
        ads::CDockWidget* targetDock = manager->findDockWidget(targetDockName);
        if (targetDock && !targetDock->isClosed() && targetDock->dockAreaWidget())
            manager->addDockWidgetTabToArea(dock, targetDock->dockAreaWidget());
        else
            manager->addDockWidget(fallbackArea, dock);
    }
    if (visible)
        dock->toggleView(true);
    else
        dock->toggleView(false);
}

} // namespace

void WindowLayout::applyDefaultLayout(QMainWindow* window)
{
    auto* manager = window->findChild<ads::CDockManager*>();
    if (!manager) return;

    // Object Window left (prominent primary browser)
    placeIfUnplaced(manager, QStringLiteral("Object Window"), ads::LeftDockWidgetArea, true);

    // Cell View right (primary reference list)
    placeIfUnplaced(manager, QStringLiteral("Cell View"), ads::RightDockWidgetArea, true);

    // Warnings bottom (hidden until errors/warnings occur)
    placeIfUnplaced(manager, QStringLiteral("Warnings"), ads::BottomDockWidgetArea, false);

    // Inspector tabbed with Warnings at bottom (hidden by default so Cell View stays unobstructed)
    placeTabIfUnplaced(manager, QStringLiteral("Inspector"), QStringLiteral("Warnings"),
                       ads::BottomDockWidgetArea, false);

    // Preview Window tabbed with Warnings at bottom (Dialog 315, hidden by default)
    placeTabIfUnplaced(manager, QStringLiteral("Preview"), QStringLiteral("Warnings"),
                       ads::BottomDockWidgetArea, false);

    // Object Palette tabbed with Warnings at bottom (hidden by default)
    placeTabIfUnplaced(manager, QStringLiteral("Object Palette"), QStringLiteral("Warnings"),
                       ads::BottomDockWidgetArea, false);

    // Landscape Editor tabbed at bottom (hidden until triggered from menu)
    placeTabIfUnplaced(manager, QStringLiteral("Landscape Editor"), QStringLiteral("Warnings"),
                       ads::BottomDockWidgetArea, false);
}

void WindowLayout::applyWorkspace(QMainWindow* window, Workspace workspace)
{
    auto* manager = window->findChild<ads::CDockManager*>();
    if (!manager) return;

    auto setVisible = [manager](const QString& name, bool visible, bool raiseTab = false) {
        if (ads::CDockWidget* dock = manager->findDockWidget(name))
        {
            dock->toggleView(visible);
            if (visible && raiseTab)
                dock->setAsCurrentTab();
        }
    };

    applyDefaultLayout(window);

    switch (workspace)
    {
    case Workspace::LevelDesign:
        setVisible(QStringLiteral("Object Window"), true, true);
        setVisible(QStringLiteral("Cell View"), true);
        setVisible(QStringLiteral("Inspector"), true, true);
        setVisible(QStringLiteral("Preview"), false);
        setVisible(QStringLiteral("Landscape Editor"), false);
        setVisible(QStringLiteral("Object Palette"), false);
        setVisible(QStringLiteral("Script Editor"), false);
        setVisible(QStringLiteral("Dialogue Editor"), false);
        break;
    case Workspace::Terrain:
        setVisible(QStringLiteral("Object Window"), false);
        setVisible(QStringLiteral("Cell View"), true, true);
        setVisible(QStringLiteral("Inspector"), false);
        setVisible(QStringLiteral("Preview"), false);
        setVisible(QStringLiteral("Script Editor"), false);
        setVisible(QStringLiteral("Dialogue Editor"), false);
        setVisible(QStringLiteral("Landscape Editor"), true, true);
        setVisible(QStringLiteral("Object Palette"), true);
        break;
    case Workspace::Quests:
        setVisible(QStringLiteral("Object Window"), true, true);
        setVisible(QStringLiteral("Dialogue Editor"), true, true);
        setVisible(QStringLiteral("Inspector"), true, true);
        setVisible(QStringLiteral("Warnings"), true, true);
        setVisible(QStringLiteral("Cell View"), false);
        setVisible(QStringLiteral("Preview"), false);
        setVisible(QStringLiteral("Landscape Editor"), false);
        setVisible(QStringLiteral("Object Palette"), false);
        setVisible(QStringLiteral("Script Editor"), false);
        break;
    case Workspace::Scripting:
        setVisible(QStringLiteral("Object Window"), true);
        setVisible(QStringLiteral("Script Editor"), true, true);
        setVisible(QStringLiteral("Warnings"), true, true);
        setVisible(QStringLiteral("Cell View"), false);
        setVisible(QStringLiteral("Inspector"), false);
        setVisible(QStringLiteral("Preview"), false);
        setVisible(QStringLiteral("Dialogue Editor"), false);
        setVisible(QStringLiteral("Landscape Editor"), false);
        setVisible(QStringLiteral("Object Palette"), false);
        break;
    case Workspace::ClassicCK:
        setVisible(QStringLiteral("Object Window"), true, true);
        setVisible(QStringLiteral("Cell View"), true, true);
        setVisible(QStringLiteral("Inspector"), true);
        setVisible(QStringLiteral("Preview"), true);
        setVisible(QStringLiteral("Landscape Editor"), false);
        setVisible(QStringLiteral("Object Palette"), false);
        setVisible(QStringLiteral("Script Editor"), false);
        setVisible(QStringLiteral("Dialogue Editor"), false);
        break;
    }
}

void WindowLayout::saveLayout(QMainWindow* window, QSettings& settings)
{
    auto* manager = window->findChild<ads::CDockManager*>();
    if (manager)
    {
        settings.setValue("adsDockState", manager->saveState());
    }
}

void WindowLayout::restoreLayout(QMainWindow* window, QSettings& settings)
{
    auto* manager = window->findChild<ads::CDockManager*>();
    if (manager)
    {
        QByteArray state = settings.value("adsDockState").toByteArray();
        if (!state.isEmpty())
        {
            if (!manager->restoreState(state))
            {
                LOG_WARNING("Failed to restore ADS dock layout; applying default");
                applyDefaultLayout(window);
            }
        }
        else
        {
            applyDefaultLayout(window);
        }
    }
    else
    {
        applyDefaultLayout(window);
    }
}