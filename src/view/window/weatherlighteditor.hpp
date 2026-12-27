#ifndef WEATHERLIGHTEDITOR_HPP
#define WEATHERLIGHTEDITOR_HPP

#include <QDialog>
#include <QTreeWidget>
#include <QTextEdit>
#include <QPushButton>
#include <QLineEdit>
#include <QLabel>
#include <QGroupBox>
#include <functional>

class QComboBox;
class Data;
struct GameSetting;
struct GlobalVariable;
class AtmospherePreviewWidget;

class WeatherLightEditor : public QDialog
{
    Q_OBJECT

public:
    WeatherLightEditor(Data* data, std::function<bool()> saveCallback = {},
                        QWidget* parent = nullptr);
    ~WeatherLightEditor();

private slots:
    void onNodeSelected(QTreeWidgetItem* item, int column);
    void onAddSetting();
    void onEditSetting();
    void onDeleteSetting();
    void onSave();

private:
    void setupUI();
    void loadSettings();
    void refreshTree();
    void updateAtmospherePreview();
    void showSettingDetails(const QString& name, const QString& value);

    Data* mData;
    std::function<bool()> mSaveCallback;
    QTreeWidget* mTree;
    QTextEdit* mDetailEdit;
    AtmospherePreviewWidget* mPreviewWidget = nullptr;
    QComboBox* mTimeOfDayCombo = nullptr;
    QPushButton* mAddSettingButton;
    QPushButton* mEditButton;
    QPushButton* mDeleteButton;
    QPushButton* mSaveButton;
    QLabel* mStatusLabel;

    QString mSelectedName;
    QString mSelectedValue;
    QString mSelectedType;
    quint32 mSelectedFormId = 0;
};

#endif // WEATHERLIGHTEDITOR_HPP
