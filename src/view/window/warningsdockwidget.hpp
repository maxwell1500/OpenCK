#ifndef WARNINGSDOCKWIDGET_HPP
#define WARNINGSDOCKWIDGET_HPP

#include <QWidget>
#include <QString>
#include <QVector>

class QComboBox;
class QTableWidget;
class QPushButton;
class QLineEdit;
struct Message;
class Messages;
class Data;

class WarningsDockWidget : public QWidget
{
    Q_OBJECT

public:
    struct WarningItem
    {
        int level = 1;       // Matches Message::Level (Info=0, Warning=1, Error=2, Critical=3)
        QString category;    // "Missing Mesh", "Broken Door Link", "Missing NPC Name", "Missing Audio"
        QString message;
        QString recordId;
        QString hint;
        QString assetPath;
    };

    explicit WarningsDockWidget(QWidget* parent = nullptr);

    void addMessage(const Message& message);
    void setMessages(const Messages& messages);
    void setWarningItems(const QVector<WarningItem>& items);
    void setDiagnosticSource(const Data* data, const QString& dataDir);
    void clear();
    int count() const;

    static QVector<WarningItem> scanProjectAssets(const Data* data, const QString& dataDir);

signals:
    void recordDoubleClicked(const QString& recordId);
    void scanAssetsRequested();

private slots:
    void onExport();
    void onScanAssets();
    void applyFilters();

private:
    void setupUI();
    void appendRow(const Message& message, const QString& category, bool isScanItem,
                   const QString& toolTip = QString());
    void removeScanRows();

    QTableWidget* mTable;
    QComboBox* mCategoryFilter = nullptr;
    QLineEdit* mFilterEdit = nullptr;
    QPushButton* mAllBtn = nullptr;
    QPushButton* mErrorsBtn = nullptr;
    QPushButton* mWarningsBtn = nullptr;
    QPushButton* mAssetsBtn = nullptr;
    QPushButton* mScanButton = nullptr;
    QPushButton* mClearButton = nullptr;
    QPushButton* mExportButton;
    int mSeverityFilter = 0; // 0 = All, 1 = Errors, 2 = Warnings, 3 = Asset Diagnostics
    QVector<Message> mStoredMessages;
    const Data* mScanData = nullptr;
    QString mScanDataDir;
};

#endif // WARNINGSDOCKWIDGET_HPP
