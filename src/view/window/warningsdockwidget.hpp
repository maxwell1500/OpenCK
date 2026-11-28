#ifndef WARNINGSDOCKWIDGET_HPP
#define WARNINGSDOCKWIDGET_HPP

#include <QWidget>
#include <QVector>

class QTableWidget;
class QPushButton;
class QLineEdit;
struct Message;
class Messages;

class WarningsDockWidget : public QWidget
{
    Q_OBJECT

public:
    explicit WarningsDockWidget(QWidget* parent = nullptr);

    void addMessage(const Message& message);
    void setMessages(const Messages& messages);
    void clear();
    int count() const;

signals:
    void recordDoubleClicked(const QString& recordId);

private slots:
    void onExport();
    void applyFilters();

private:
    void setupUI();
    QTableWidget* mTable;
    QLineEdit* mFilterEdit = nullptr;
    QPushButton* mAllBtn = nullptr;
    QPushButton* mErrorsBtn = nullptr;
    QPushButton* mWarningsBtn = nullptr;
    QPushButton* mClearButton = nullptr;
    QPushButton* mExportButton;
    int mSeverityFilter = 0; // 0 = All, 1 = Errors, 2 = Warnings
    QVector<Message> mStoredMessages;
};

#endif // WARNINGSDOCKWIDGET_HPP
