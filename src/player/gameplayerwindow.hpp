#ifndef GAMEPLAYERWINDOW_HPP
#define GAMEPLAYERWINDOW_HPP

#include "gameruntimestate.hpp"

#include <QMainWindow>
#include <QPoint>
#include <QSet>
#include <QString>

class QEvent;
class QLabel;
class QListWidget;
class QProgressBar;
class QPushButton;
class QResizeEvent;
class QShowEvent;
class QSlider;
class QTabWidget;
class QTimer;
class NifViewportWidget;
class WavePlayer;

class GamePlayerWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit GamePlayerWindow(QWidget* parent = nullptr);
    ~GamePlayerWindow() override;

    bool startFromGameJson(const QString& gameJsonPath,
                           QString* errorOut = nullptr,
                           const GameOwnershipGuard::InstallScannerFn& customScanner = {});

    bool startFromPlugin(const QString& pluginPath,
                         const QString& dataDir,
                         const QString& startCell = QString(),
                         const QString& retailFallbackDataDir = QString(),
                         QString* errorOut = nullptr);

    void setShowTitleScreenOnStart(bool show);
    bool showTitleScreenOnStart() const { return m_showTitleOnStart; }

    GameRuntimeState* runtimeState() const { return m_runtime; }
    NifViewportWidget* viewport() const { return m_viewport; }

protected:
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    bool event(QEvent* event) override;

private slots:
    void onSimulationTick();
    void onCellChanged(const QString& cellEditorId);
    void onRefVisibilityChanged(quint32 formId, bool visible);
    void onRefTransformChanged(quint32 formId, const QVector3D& position, const QVector3D& rotation);

private:
    enum class OverlayMode
    {
        Playing,
        TitleScreen,
        PauseMenu,
        Dialogue,
        InventoryJournal
    };

    void setupUi();
    void applyGenreAtmosphere();
    void syncViewportFromCell();
    void syncHud();
    void layoutOverlays();
    void setOverlayMode(OverlayMode mode);
    void setPointerLocked(bool locked);
    bool handleViewportEvent(QEvent* event);
    void updateMovementVector();

    void refreshDialogueOverlay();
    void refreshInventoryJournalOverlay();
    void performQuickSave();
    void performQuickLoad();
    void playWaveFile(const QString& wavPath);

    QString quickSavePath() const;

    GameRuntimeState* m_runtime = nullptr;
    NifViewportWidget* m_viewport = nullptr;
    WavePlayer* m_wavePlayer = nullptr;
    QTimer* m_tickTimer = nullptr;

    bool m_showTitleOnStart = true;
    OverlayMode m_overlayMode = OverlayMode::TitleScreen;
    bool m_pointerLocked = false;
    bool m_ignoringWarpMove = false;
    QPoint m_lastCenterGlobal;
    QSet<int> m_pressedKeys;
    float m_mouseSensitivity = 0.16f;
    float m_volume = 0.8f;
    QString m_splashPath;

    // HUD widgets (mouse-transparent)
    QWidget* m_hudOverlay = nullptr;
    QProgressBar* m_healthBar = nullptr;
    QProgressBar* m_magickaBar = nullptr;
    QProgressBar* m_staminaBar = nullptr;
    QLabel* m_equipLabel = nullptr;
    QLabel* m_questLabel = nullptr;
    QLabel* m_notifLabel = nullptr;
    QLabel* m_crosshairLabel = nullptr;
    QLabel* m_promptLabel = nullptr;
    QLabel* m_genreStatusLabel = nullptr;
    QLabel* m_controlsHintLabel = nullptr;

    // Title screen overlay
    QWidget* m_titleOverlay = nullptr;
    QLabel* m_titleSplashLabel = nullptr;
    QLabel* m_titleHeading = nullptr;
    QLabel* m_titleSubheading = nullptr;
    QPushButton* m_titleContinueBtn = nullptr;

    // Pause menu overlay
    QWidget* m_pauseOverlay = nullptr;
    QWidget* m_settingsPanel = nullptr;
    QSlider* m_sensitivitySlider = nullptr;
    QLabel* m_sensitivityValueLabel = nullptr;
    QSlider* m_volumeSlider = nullptr;
    QLabel* m_volumeValueLabel = nullptr;
    QPushButton* m_fullscreenToggleBtn = nullptr;

    // Dialogue overlay
    QWidget* m_dialogueOverlay = nullptr;
    QLabel* m_dialogueSpeakerLabel = nullptr;
    QLabel* m_dialogueResponseLabel = nullptr;
    QListWidget* m_dialogueTopicList = nullptr;

    // Inventory & Journal overlay
    QWidget* m_invJournalOverlay = nullptr;
    QTabWidget* m_invJournalTabs = nullptr;
    QListWidget* m_inventoryList = nullptr;
    QListWidget* m_spellList = nullptr;
    QListWidget* m_questList = nullptr;
};

#endif // GAMEPLAYERWINDOW_HPP
