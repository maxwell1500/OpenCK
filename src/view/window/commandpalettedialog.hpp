#ifndef COMMANDPALETTEDIALOG_HPP
#define COMMANDPALETTEDIALOG_HPP

#include <QDialog>
#include <QList>

class QAction;
class QLineEdit;
class QListWidget;
class QMainWindow;

/// VS Code / Blender-style fuzzy Command Palette (Ctrl+K) that indexes
/// every menu action in MainWindow so users can invoke any tool or command quickly.
class CommandPaletteDialog : public QDialog
{
    Q_OBJECT

public:
    explicit CommandPaletteDialog(QMainWindow* mainWindow, QWidget* parent = nullptr);

protected:
    bool eventFilter(QObject* obj, QEvent* event) override;

private slots:
    void filterCommands(const QString& query);
    void activateCurrentItem();

private:
    struct Entry {
        QString label;
        QString category;
        QString shortcut;
        QAction* action = nullptr;
    };

    void collectActions(QMainWindow* mainWindow);
    void collectFromMenu(class QMenu* menu, const QString& prefix);

    QLineEdit* mSearchEdit = nullptr;
    QListWidget* mResultsList = nullptr;
    QList<Entry> mEntries;
};

#endif // COMMANDPALETTEDIALOG_HPP
