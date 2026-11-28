#include "commandpalettedialog.hpp"

#include <QAction>
#include <QEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QSet>
#include <QVBoxLayout>

CommandPaletteDialog::CommandPaletteDialog(QMainWindow* mainWindow, QWidget* parent)
    : QDialog(parent ? parent : mainWindow)
{
    setWindowTitle(tr("Command Palette"));
    setWindowFlags(windowFlags() | Qt::FramelessWindowHint | Qt::Popup);
    setMinimumSize(540, 380);
    resize(560, 400);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(6);

    mSearchEdit = new QLineEdit(this);
    mSearchEdit->setPlaceholderText(tr("Type a command, editor, or tool name..."));
    mSearchEdit->setClearButtonEnabled(true);
    mSearchEdit->installEventFilter(this);
    layout->addWidget(mSearchEdit);

    mResultsList = new QListWidget(this);
    mResultsList->setUniformItemSizes(true);
    layout->addWidget(mResultsList, 1);

    auto* hintLabel = new QLabel(tr("Enter to run  |  Up/Down to navigate  |  Esc to close"), this);
    hintLabel->setProperty("role", "muted");
    layout->addWidget(hintLabel);

    collectActions(mainWindow);
    filterCommands(QString());

    connect(mSearchEdit, &QLineEdit::textChanged, this, &CommandPaletteDialog::filterCommands);
    connect(mSearchEdit, &QLineEdit::returnPressed, this, &CommandPaletteDialog::activateCurrentItem);
    connect(mResultsList, &QListWidget::itemActivated, this, [this](QListWidgetItem*) {
        activateCurrentItem();
    });

    if (mainWindow)
    {
        const QPoint topCenter = mainWindow->mapToGlobal(
            QPoint(mainWindow->width() / 2 - width() / 2, 54));
        move(topCenter);
    }

    mSearchEdit->setFocus();
}

void CommandPaletteDialog::collectActions(QMainWindow* mainWindow)
{
    if (!mainWindow || !mainWindow->menuBar())
        return;

    QSet<QAction*> seen;
    for (QAction* topAct : mainWindow->menuBar()->actions())
    {
        if (QMenu* menu = topAct->menu())
        {
            QString title = menu->title();
            title.remove(QLatin1Char('&'));
            collectFromMenu(menu, title);
        }
    }
}

void CommandPaletteDialog::collectFromMenu(QMenu* menu, const QString& prefix)
{
    if (!menu)
        return;

    for (QAction* act : menu->actions())
    {
        if (act->isSeparator())
            continue;
        if (QMenu* sub = act->menu())
        {
            QString subTitle = sub->title();
            subTitle.remove(QLatin1Char('&'));
            collectFromMenu(sub, prefix + QStringLiteral(" > ") + subTitle);
            continue;
        }
        if (!act->isEnabled())
            continue;

        QString text = act->text();
        text.remove(QLatin1Char('&'));
        if (text.isEmpty())
            continue;

        Entry e;
        e.label = text;
        e.category = prefix;
        e.shortcut = act->shortcut().toString(QKeySequence::NativeText);
        e.action = act;
        mEntries.append(e);
    }
}

void CommandPaletteDialog::filterCommands(const QString& query)
{
    mResultsList->clear();
    const QString q = query.trimmed();

    for (int i = 0; i < mEntries.size(); ++i)
    {
        const Entry& e = mEntries[i];
        const QString full = e.category + QStringLiteral(": ") + e.label;
        if (!q.isEmpty() && !full.contains(q, Qt::CaseInsensitive))
            continue;

        QString display = full;
        if (!e.shortcut.isEmpty())
            display += QStringLiteral("    [") + e.shortcut + QStringLiteral("]");

        auto* item = new QListWidgetItem(display, mResultsList);
        if (!e.action->icon().isNull())
            item->setIcon(e.action->icon());
        item->setData(Qt::UserRole, i);
    }

    if (mResultsList->count() > 0)
        mResultsList->setCurrentRow(0);
}

void CommandPaletteDialog::activateCurrentItem()
{
    QListWidgetItem* item = mResultsList->currentItem();
    if (!item)
        return;

    const int idx = item->data(Qt::UserRole).toInt();
    if (idx < 0 || idx >= mEntries.size())
        return;

    QAction* act = mEntries[idx].action;
    accept();
    if (act && act->isEnabled())
        act->trigger();
}

bool CommandPaletteDialog::eventFilter(QObject* obj, QEvent* event)
{
    if (obj == mSearchEdit && event->type() == QEvent::KeyPress)
    {
        auto* ke = static_cast<QKeyEvent*>(event);
        if (ke->key() == Qt::Key_Down && mResultsList->count() > 0)
        {
            int next = qMin(mResultsList->currentRow() + 1, mResultsList->count() - 1);
            mResultsList->setCurrentRow(next);
            return true;
        }
        if (ke->key() == Qt::Key_Up && mResultsList->count() > 0)
        {
            int prev = qMax(mResultsList->currentRow() - 1, 0);
            mResultsList->setCurrentRow(prev);
            return true;
        }
        if (ke->key() == Qt::Key_Escape)
        {
            reject();
            return true;
        }
    }
    return QDialog::eventFilter(obj, event);
}
