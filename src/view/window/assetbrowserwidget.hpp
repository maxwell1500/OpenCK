#ifndef ASSETBROWSERWIDGET_HPP
#define ASSETBROWSERWIDGET_HPP

#include <QWidget>
#include <QTreeView>
#include <QListView>
#include <QFileSystemModel>
#include <QComboBox>
#include <QLineEdit>
#include <QSplitter>
#include <QLabel>
#include <QMap>
#include <QPlainTextEdit>
#include <QPoint>
#include <QOpenGLBuffer>
#include <QOpenGLVertexArrayObject>

class QOpenGLContext;
class QOffscreenSurface;
class QOpenGLShaderProgram;
class AssetToolCliBridge;

#include "../../../model/tools/iconrenderer.hpp"

class AssetBrowserWidget : public QWidget
{
    Q_OBJECT

public:
    explicit AssetBrowserWidget(QWidget* parent = nullptr);
    ~AssetBrowserWidget();

    void setDataDirectories(const QStringList& dirs);
    void setProjectRoot(const QString& projectDir);

signals:
    void assetSelected(const QString& filePath, const QString& fileType);
    void assetDoubleClicked(const QString& filePath);
    void assetDragged(const QString& filePath);

private slots:
    void onDirectoryChanged(const QModelIndex& index);
    void onFileSelected(const QModelIndex& index);
    void onFileDoubleClicked(const QModelIndex& index);
    void onFilterChanged(int index);
    void onSearchTextChanged(const QString& text);
    void onFileContextMenu(const QPoint& pos);
    void generateIcon();
    void importFbxAsNif();
    void convertSelectionToDds();
    void packageSelectionMaterial();
    void showToolchainStatus();

private:
    void setupUI();
    void setupConnections();
    QString selectedFilePath() const;
    bool eventFilter(QObject* obj, QEvent* event) override;
    QString fileTypeForExtension(const QString& ext) const;
    void updatePreview(const QString& filePath);
    void clearPreview();
    QPixmap generateNifThumbnail(const QString& filePath);
    QStringList scanDependencies(const QString& filePath);
    void initPreviewGL();
    void runIconRender(const QString& nifPath, IconRenderer::Context ctx);

    QSplitter* mMainSplitter;
    QTreeView* mDirTree;
    QListView* mFileList;
    QFileSystemModel* mDirModel;
    QFileSystemModel* mFileModel;
    QComboBox* mFilterCombo;
    QLineEdit* mSearchEdit;
    QLabel* mPreviewLabel;
    QLabel* mPreviewImage;
    QLabel* mFileInfoLabel;
    QLabel* mPipelineStatusLabel;
    QPlainTextEdit* mPipelineLog;
    AssetToolCliBridge* mCliBridge;
    QStringList mDataDirs;
    enum class FilterMode { All, Models, Textures, Sounds, Scripts, Plugins };
    FilterMode mCurrentFilter;
    QStringList mModelExts;
    QStringList mTextureExts;
    QStringList mSoundExts;
    QStringList mScriptExts;
    QStringList mPluginExts;
    QString mProjectRoot;

    QMap<QString, QStringList> mDependencies;
    QMap<QString, QPixmap> mThumbnailCache;

    QOpenGLContext* mPreviewGLContext;
    QOffscreenSurface* mPreviewOffscreen;
    QOpenGLShaderProgram* mPreviewShader;
    QOpenGLBuffer* mPreviewVBO;
    QOpenGLBuffer* mPreviewIBO;
    QOpenGLVertexArrayObject* mPreviewVAO;
    bool mPreviewGLInitialized;
    QPoint mDragStartPos;
    QString mPendingIconPath;
    QString mPendingFbxPath;
};

#endif // ASSETBROWSERWIDGET_HPP
