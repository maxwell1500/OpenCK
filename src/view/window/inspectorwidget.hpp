#ifndef INSPECTORWIDGET_HPP
#define INSPECTORWIDGET_HPP

#include <QWidget>

class QScrollArea;
class QTableWidget;
class QLabel;
class QPushButton;

namespace openck {
class EditorPropertyGrid;
class FormComponents;
}

class InspectorWidget : public QWidget
{
    Q_OBJECT

public:
    explicit InspectorWidget(QWidget* parent = nullptr);
    ~InspectorWidget();

public slots:
    void onRecordSelected(int categoryId, int recordIndex, const QString& editorId);
    void clear();
    void showComponents(openck::FormComponents* components, const QString& title,
                        const QString& summary = QString());

private:
    QScrollArea* m_scrollArea;
    openck::EditorPropertyGrid* m_grid;
    QLabel* m_titleLabel;
    QLabel* m_summaryLabel = nullptr;
    QLabel* m_emptyHintLabel = nullptr;
    QPushButton* m_applyButton = nullptr;
    QTableWidget* m_subRecordsTable;
    openck::FormComponents* m_currentComponents;
    QString m_currentFormIdKey;
};

#endif // INSPECTORWIDGET_HPP
