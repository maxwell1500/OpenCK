#ifndef TES3TO5MIGRATEDIALOG_HPP
#define TES3TO5MIGRATEDIALOG_HPP

#include <QDialog>

#include "../../model/tools/tes3to5migrator.hpp"

class QCheckBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QStackedWidget;

class Tes3To5MigrateDialog : public QDialog
{
    Q_OBJECT

public:
    explicit Tes3To5MigrateDialog(QWidget* parent = nullptr);
    ~Tes3To5MigrateDialog() override;

    QString outputPluginPath() const { return mOutputPluginPath; }
    QString outputDataDir() const { return mOutputDataDir; }

signals:
    void openOutputRequested(const QString& pluginPath, const QString& dataDir);
    void playOutputRequested(const QString& pluginPath, const QString& dataDir);

private slots:
    void onBrowseSource();
    void onBrowseSourceData();
    void onBrowseOutputDir();
    void onMigrate();
    void onOpenOutput();
    void onPlayOutput();

private:
    void setupUi();
    void appendLog(const QString& line);
    void showReport(const MigrationReport& report);

    QStackedWidget* mStack = nullptr;
    QLineEdit* mSourceEdit = nullptr;
    QLineEdit* mSourceDataEdit = nullptr;
    QLineEdit* mOutputDirEdit = nullptr;
    QLineEdit* mOutputNameEdit = nullptr;
    QCheckBox* mMasterCheck = nullptr;
    QPushButton* mMigrateBtn = nullptr;
    QPlainTextEdit* mProgressLog = nullptr;

    QLabel* mSummaryLabel = nullptr;
    QPlainTextEdit* mReportText = nullptr;
    QPushButton* mOpenOutputBtn = nullptr;
    QPushButton* mPlayOutputBtn = nullptr;

    QString mOutputPluginPath;
    QString mOutputDataDir;
};

#endif // TES3TO5MIGRATEDIALOG_HPP
