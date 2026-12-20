#include "gameplayerwindow.hpp"

#include "../view/window/nifviewportwidget.hpp"
#include "../view/window/waveplayer.hpp"

#include <QApplication>
#include <QCloseEvent>
#include <QCursor>
#include <QDataStream>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QMouseEvent>
#include <QOpenGLWidget>
#include <QPixmap>
#include <QProgressBar>
#include <QPushButton>
#include <QResizeEvent>
#include <QShowEvent>
#include <QSlider>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <cstring>

namespace
{

bool decodeWavFile(const QString& filePath, QVector<float>& samplesOut, int& sampleRateOut)
{
    samplesOut.clear();
    sampleRateOut = 0;

    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly))
        return false;

    QDataStream ds(&f);
    ds.setByteOrder(QDataStream::LittleEndian);

    char riffId[4];
    if (ds.readRawData(riffId, 4) != 4 || std::memcmp(riffId, "RIFF", 4) != 0)
        return false;

    quint32 fileSize = 0;
    ds >> fileSize;
    Q_UNUSED(fileSize);

    char waveId[4];
    if (ds.readRawData(waveId, 4) != 4 || std::memcmp(waveId, "WAVE", 4) != 0)
        return false;

    quint16 channels = 0;
    quint32 sampleRate = 0;
    quint16 bitsPerSample = 0;
    quint32 dataSize = 0;
    bool fmtFound = false;

    while (!ds.atEnd())
    {
        char chunkId[4];
        if (ds.readRawData(chunkId, 4) != 4)
            break;
        quint32 chunkSize = 0;
        ds >> chunkSize;

        if (std::memcmp(chunkId, "fmt ", 4) == 0)
        {
            quint16 audioFormat = 0;
            ds >> audioFormat;
            if (audioFormat != 1)
                return false;
            quint32 byteRate = 0;
            quint16 blockAlign = 0;
            ds >> channels >> sampleRate >> byteRate >> blockAlign >> bitsPerSample;
            if (chunkSize > 16)
                f.seek(f.pos() + static_cast<qint64>(chunkSize - 16));
            fmtFound = true;
        }
        else if (std::memcmp(chunkId, "data", 4) == 0)
        {
            dataSize = chunkSize;
            break;
        }
        else
        {
            f.seek(f.pos() + static_cast<qint64>(chunkSize));
        }
    }

    if (!fmtFound || dataSize == 0 || sampleRate == 0 || channels == 0)
        return false;

    const int bytesPerSample = bitsPerSample / 8;
    if (bytesPerSample != 1 && bytesPerSample != 2 && bytesPerSample != 3)
        return false;

    const QByteArray rawData = f.read(static_cast<qint64>(dataSize));
    const int frameSize = static_cast<int>(channels) * bytesPerSample;
    const int totalFrames = rawData.size() / frameSize;
    if (totalFrames <= 0)
        return false;

    samplesOut.resize(totalFrames);
    const char* ptr = rawData.constData();
    for (int i = 0; i < totalFrames; ++i)
    {
        float sum = 0.0f;
        for (quint16 ch = 0; ch < channels; ++ch)
        {
            if (bitsPerSample == 16)
            {
                qint16 val = 0;
                std::memcpy(&val, ptr, 2);
                sum += static_cast<float>(val) / 32768.0f;
                ptr += 2;
            }
            else if (bitsPerSample == 8)
            {
                const quint8 uval = static_cast<quint8>(*ptr);
                sum += (static_cast<float>(uval) - 128.0f) / 128.0f;
                ptr += 1;
            }
            else if (bitsPerSample == 24)
            {
                const qint32 val = static_cast<qint32>(static_cast<quint8>(ptr[0]))
                    | (static_cast<qint32>(static_cast<quint8>(ptr[1])) << 8)
                    | (static_cast<qint32>(static_cast<qint8>(ptr[2])) << 16);
                sum += static_cast<float>(val) / 8388608.0f;
                ptr += 3;
            }
        }
        samplesOut[i] = sum / static_cast<float>(channels);
    }

    sampleRateOut = static_cast<int>(sampleRate);
    return true;
}

QString panelCardStyle()
{
    return QStringLiteral(
        "QFrame { background-color: rgba(18, 22, 30, 225); border: 1px solid rgba(160, 180, 210, 90); border-radius: 8px; }"
        "QLabel { color: #e8eef7; background: transparent; border: none; }"
        "QPushButton { background-color: #2c384a; color: #f0f4fa; border: 1px solid #4a5d78; border-radius: 4px; padding: 8px 16px; font-weight: 600; }"
        "QPushButton:hover { background-color: #3b4b63; }"
        "QPushButton:disabled { color: #7e8a9c; background-color: #202733; }"
        "QListWidget { background-color: rgba(12, 16, 22, 220); color: #e8eef7; border: 1px solid #3c4b61; border-radius: 4px; }"
        "QListWidget::item { padding: 6px 8px; }"
        "QListWidget::item:selected { background-color: #365278; }"
        "QTabWidget::pane { border: 1px solid #3c4b61; background: rgba(14, 18, 24, 210); }"
        "QTabBar::tab { background: #222b38; color: #c4d0e0; padding: 6px 14px; border: 1px solid #3c4b61; }"
        "QTabBar::tab:selected { background: #34445a; color: #ffffff; }"
    );
}

} // namespace

GamePlayerWindow::GamePlayerWindow(QWidget* parent)
    : QMainWindow(parent)
    , m_runtime(new GameRuntimeState(this))
    , m_viewport(new NifViewportWidget(this))
    , m_wavePlayer(new WavePlayer(this))
    , m_tickTimer(new QTimer(this))
{
    setupUi();

    connect(m_runtime, &GameRuntimeState::cellChanged,
            this, &GamePlayerWindow::onCellChanged);
    connect(m_runtime, &GameRuntimeState::refVisibilityChanged,
            this, &GamePlayerWindow::onRefVisibilityChanged);
    connect(m_runtime, &GameRuntimeState::refTransformChanged,
            this, &GamePlayerWindow::onRefTransformChanged);

    m_tickTimer->setInterval(16); // ~60 Hz
    connect(m_tickTimer, &QTimer::timeout,
            this, &GamePlayerWindow::onSimulationTick);
}

GamePlayerWindow::~GamePlayerWindow()
{
    setPointerLocked(false);
    m_tickTimer->stop();
}

void GamePlayerWindow::setupUi()
{
    resize(1280, 720);
    setWindowTitle(tr("OpenCK Player"));

    m_viewport->setFirstPersonCameraEnabled(true);
    m_viewport->setRuntimeEventFilter([this](QEvent* ev) {
        return handleViewportEvent(ev);
    });
    setCentralWidget(m_viewport);

    // 1. Transparent HUD Overlay
    m_hudOverlay = new QWidget(m_viewport);
    m_hudOverlay->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    m_hudOverlay->setStyleSheet(QStringLiteral("background: transparent;"));

    auto* hudLayout = new QVBoxLayout(m_hudOverlay);
    hudLayout->setContentsMargins(16, 14, 16, 16);

    auto* topRow = new QHBoxLayout();
    m_notifLabel = new QLabel(m_hudOverlay);
    m_notifLabel->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    m_notifLabel->setWordWrap(true);
    m_notifLabel->setMaximumWidth(560);
    m_notifLabel->setStyleSheet(QStringLiteral(
        "color: #f6e7a8; background: rgba(12, 14, 18, 130); padding: 6px 10px; border-radius: 4px; font-weight: 600;"));
    m_notifLabel->setVisible(false);
    topRow->addWidget(m_notifLabel, 0, Qt::AlignTop | Qt::AlignLeft);
    topRow->addStretch(1);

    m_questLabel = new QLabel(m_hudOverlay);
    m_questLabel->setAlignment(Qt::AlignTop | Qt::AlignRight);
    m_questLabel->setWordWrap(true);
    m_questLabel->setMaximumWidth(360);
    m_questLabel->setStyleSheet(QStringLiteral(
        "color: #e6eef8; background: rgba(12, 14, 18, 145); padding: 8px 12px; border-radius: 4px;"));
    topRow->addWidget(m_questLabel, 0, Qt::AlignTop | Qt::AlignRight);
    hudLayout->addLayout(topRow);

    hudLayout->addStretch(1);

    m_crosshairLabel = new QLabel(QStringLiteral("+"), m_hudOverlay);
    m_crosshairLabel->setAlignment(Qt::AlignCenter);
    m_crosshairLabel->setStyleSheet(QStringLiteral("color: rgba(255, 255, 255, 215); font-size: 20px; font-weight: bold;"));
    hudLayout->addWidget(m_crosshairLabel, 0, Qt::AlignCenter);

    m_promptLabel = new QLabel(m_hudOverlay);
    m_promptLabel->setAlignment(Qt::AlignCenter);
    m_promptLabel->setStyleSheet(QStringLiteral(
        "color: #ffffff; background: rgba(10, 12, 16, 175); padding: 5px 12px; border-radius: 4px; font-weight: 600;"));
    m_promptLabel->setVisible(false);
    hudLayout->addWidget(m_promptLabel, 0, Qt::AlignCenter);

    hudLayout->addStretch(1);

    auto* bottomRow = new QHBoxLayout();
    auto* barsBox = new QFrame(m_hudOverlay);
    barsBox->setStyleSheet(QStringLiteral("QFrame { background: rgba(12, 14, 18, 165); border-radius: 6px; padding: 6px; }"));
    auto* barsLayout = new QVBoxLayout(barsBox);
    barsLayout->setContentsMargins(8, 6, 8, 6);
    barsLayout->setSpacing(4);

    auto makeBar = [&](const QString& colorHex) {
        auto* bar = new QProgressBar(barsBox);
        bar->setFixedSize(210, 14);
        bar->setRange(0, 100);
        bar->setValue(100);
        bar->setTextVisible(true);
        bar->setStyleSheet(QStringLiteral(
            "QProgressBar { border: 1px solid #444c5a; border-radius: 3px; background: #14171c; color: #ffffff; font-size: 10px; text-align: center; }"
            "QProgressBar::chunk { background-color: %1; }").arg(colorHex));
        return bar;
    };

    m_healthBar = makeBar(QStringLiteral("#c93838"));
    m_magickaBar = makeBar(QStringLiteral("#2c6ed5"));
    m_staminaBar = makeBar(QStringLiteral("#2e9c55"));
    barsLayout->addWidget(m_healthBar);
    barsLayout->addWidget(m_magickaBar);
    barsLayout->addWidget(m_staminaBar);

    m_equipLabel = new QLabel(barsBox);
    m_equipLabel->setStyleSheet(QStringLiteral("color: #cfd8e3; font-size: 11px;"));
    barsLayout->addWidget(m_equipLabel);

    m_genreStatusLabel = new QLabel(barsBox);
    m_genreStatusLabel->setStyleSheet(QStringLiteral("color: #f6d57a; font-size: 12px; font-weight: 600;"));
    barsLayout->addWidget(m_genreStatusLabel);

    bottomRow->addWidget(barsBox, 0, Qt::AlignLeft | Qt::AlignBottom);
    bottomRow->addStretch(1);

    m_controlsHintLabel = new QLabel(
        tr("WASD Move | Shift Sprint | Space Jump | LMB Attack | RMB/Q Spell | E Interact | Tab Inv/Journal | F5/F9 Save/Load | Esc Pause"),
        m_hudOverlay);
    m_controlsHintLabel->setStyleSheet(QStringLiteral(
        "color: rgba(220, 228, 240, 200); background: rgba(12, 14, 18, 130); padding: 4px 8px; border-radius: 4px; font-size: 11px;"));
    bottomRow->addWidget(m_controlsHintLabel, 0, Qt::AlignRight | Qt::AlignBottom);

    hudLayout->addLayout(bottomRow);

    // 2. Title Screen Overlay
    m_titleOverlay = new QWidget(m_viewport);
    m_titleOverlay->setStyleSheet(QStringLiteral("background-color: rgba(10, 14, 20, 210);"));
    m_titleSplashLabel = new QLabel(m_titleOverlay);
    m_titleSplashLabel->setScaledContents(true);
    m_titleSplashLabel->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    m_titleSplashLabel->setVisible(false);
    auto* titleOuter = new QVBoxLayout(m_titleOverlay);
    titleOuter->addStretch(1);
    auto* titleCard = new QFrame(m_titleOverlay);
    titleCard->setFixedWidth(420);
    titleCard->setStyleSheet(panelCardStyle());
    auto* titleLayout = new QVBoxLayout(titleCard);
    titleLayout->setContentsMargins(28, 28, 28, 28);
    titleLayout->setSpacing(12);

    m_titleHeading = new QLabel(tr("OpenCK Game"), titleCard);
    m_titleHeading->setAlignment(Qt::AlignCenter);
    m_titleHeading->setWordWrap(true);
    m_titleHeading->setStyleSheet(QStringLiteral("font-size: 24px; font-weight: bold; color: #f6d57a;"));
    titleLayout->addWidget(m_titleHeading);

    m_titleSubheading = new QLabel(tr("Standalone Playable Runtime"), titleCard);
    m_titleSubheading->setAlignment(Qt::AlignCenter);
    m_titleSubheading->setWordWrap(true);
    titleLayout->addWidget(m_titleSubheading);

    auto* newGameBtn = new QPushButton(tr("New Game"), titleCard);
    connect(newGameBtn, &QPushButton::clicked, this, [this]() {
        setOverlayMode(OverlayMode::Playing);
        setPointerLocked(true);
    });
    titleLayout->addWidget(newGameBtn);

    m_titleContinueBtn = new QPushButton(tr("Continue (Quick Save)"), titleCard);
    connect(m_titleContinueBtn, &QPushButton::clicked, this, [this]() {
        performQuickLoad();
        setOverlayMode(OverlayMode::Playing);
        setPointerLocked(true);
    });
    titleLayout->addWidget(m_titleContinueBtn);

    auto* titleQuitBtn = new QPushButton(tr("Quit"), titleCard);
    connect(titleQuitBtn, &QPushButton::clicked, this, &QWidget::close);
    titleLayout->addWidget(titleQuitBtn);

    titleOuter->addWidget(titleCard, 0, Qt::AlignCenter);
    titleOuter->addStretch(1);

    // 3. Pause Menu Overlay
    m_pauseOverlay = new QWidget(m_viewport);
    m_pauseOverlay->setStyleSheet(QStringLiteral("background-color: rgba(10, 14, 20, 175);"));
    auto* pauseOuter = new QVBoxLayout(m_pauseOverlay);
    pauseOuter->addStretch(1);
    auto* pauseCard = new QFrame(m_pauseOverlay);
    pauseCard->setFixedWidth(340);
    pauseCard->setStyleSheet(panelCardStyle());
    auto* pauseLayout = new QVBoxLayout(pauseCard);
    pauseLayout->setContentsMargins(24, 24, 24, 24);
    pauseLayout->setSpacing(10);

    auto* pauseTitle = new QLabel(tr("Paused"), pauseCard);
    pauseTitle->setAlignment(Qt::AlignCenter);
    pauseTitle->setStyleSheet(QStringLiteral("font-size: 20px; font-weight: bold;"));
    pauseLayout->addWidget(pauseTitle);

    auto* resumeBtn = new QPushButton(tr("Resume"), pauseCard);
    connect(resumeBtn, &QPushButton::clicked, this, [this]() {
        setOverlayMode(OverlayMode::Playing);
        setPointerLocked(true);
    });
    pauseLayout->addWidget(resumeBtn);

    auto* saveBtn = new QPushButton(tr("Quick Save (F5)"), pauseCard);
    connect(saveBtn, &QPushButton::clicked, this, [this]() {
        performQuickSave();
    });
    pauseLayout->addWidget(saveBtn);

    auto* loadBtn = new QPushButton(tr("Quick Load (F9)"), pauseCard);
    connect(loadBtn, &QPushButton::clicked, this, [this]() {
        performQuickLoad();
        setOverlayMode(OverlayMode::Playing);
    });
    pauseLayout->addWidget(loadBtn);

    auto* invBtn = new QPushButton(tr("Inventory & Journal (Tab)"), pauseCard);
    connect(invBtn, &QPushButton::clicked, this, [this]() {
        refreshInventoryJournalOverlay();
        setOverlayMode(OverlayMode::InventoryJournal);
    });
    pauseLayout->addWidget(invBtn);

    auto* settingsBtn = new QPushButton(tr("Settings"), pauseCard);
    connect(settingsBtn, &QPushButton::clicked, this, [this]() {
        if (m_settingsPanel)
            m_settingsPanel->setVisible(!m_settingsPanel->isVisible());
    });
    pauseLayout->addWidget(settingsBtn);

    // Collapsible Settings panel inside pause card (applies live immediately)
    m_settingsPanel = new QWidget(pauseCard);
    auto* settingsLayout = new QVBoxLayout(m_settingsPanel);
    settingsLayout->setContentsMargins(6, 6, 6, 6);
    settingsLayout->setSpacing(6);

    auto* sensHeader = new QHBoxLayout();
    sensHeader->addWidget(new QLabel(tr("Mouse Sensitivity"), m_settingsPanel));
    m_sensitivityValueLabel = new QLabel(QString::number(m_mouseSensitivity, 'f', 2), m_settingsPanel);
    sensHeader->addStretch(1);
    sensHeader->addWidget(m_sensitivityValueLabel);
    settingsLayout->addLayout(sensHeader);

    m_sensitivitySlider = new QSlider(Qt::Horizontal, m_settingsPanel);
    m_sensitivitySlider->setRange(2, 60);
    m_sensitivitySlider->setValue(qBound(2, qRound(m_mouseSensitivity * 100.0f), 60));
    connect(m_sensitivitySlider, &QSlider::valueChanged, this, [this](int val) {
        m_mouseSensitivity = static_cast<float>(val) / 100.0f;
        if (m_sensitivityValueLabel)
            m_sensitivityValueLabel->setText(QString::number(m_mouseSensitivity, 'f', 2));
    });
    settingsLayout->addWidget(m_sensitivitySlider);

    auto* volHeader = new QHBoxLayout();
    volHeader->addWidget(new QLabel(tr("Master Volume"), m_settingsPanel));
    m_volumeValueLabel = new QLabel(QStringLiteral("%1%").arg(qRound(m_volume * 100.0f)), m_settingsPanel);
    volHeader->addStretch(1);
    volHeader->addWidget(m_volumeValueLabel);
    settingsLayout->addLayout(volHeader);

    m_volumeSlider = new QSlider(Qt::Horizontal, m_settingsPanel);
    m_volumeSlider->setRange(0, 100);
    m_volumeSlider->setValue(qBound(0, qRound(m_volume * 100.0f), 100));
    connect(m_volumeSlider, &QSlider::valueChanged, this, [this](int val) {
        m_volume = static_cast<float>(val) / 100.0f;
        if (m_volumeValueLabel)
            m_volumeValueLabel->setText(QStringLiteral("%1%").arg(val));
    });
    settingsLayout->addWidget(m_volumeSlider);

    m_fullscreenToggleBtn = new QPushButton(tr("Toggle Fullscreen / Windowed"), m_settingsPanel);
    connect(m_fullscreenToggleBtn, &QPushButton::clicked, this, [this]() {
        if (isFullScreen())
            showNormal();
        else
            showFullScreen();
        if (m_fullscreenToggleBtn)
            m_fullscreenToggleBtn->setText(isFullScreen() ? tr("Switch to Windowed") : tr("Switch to Fullscreen"));
    });
    settingsLayout->addWidget(m_fullscreenToggleBtn);

    m_settingsPanel->setVisible(false);
    pauseLayout->addWidget(m_settingsPanel);

    auto* quitBtn = new QPushButton(tr("Quit"), pauseCard);
    connect(quitBtn, &QPushButton::clicked, this, &QWidget::close);
    pauseLayout->addWidget(quitBtn);

    pauseOuter->addWidget(pauseCard, 0, Qt::AlignCenter);
    pauseOuter->addStretch(1);

    // 4. Dialogue Overlay
    m_dialogueOverlay = new QWidget(m_viewport);
    m_dialogueOverlay->setStyleSheet(QStringLiteral("background-color: rgba(8, 10, 14, 150);"));
    auto* dlgOuter = new QVBoxLayout(m_dialogueOverlay);
    dlgOuter->addStretch(1);
    auto* dlgCard = new QFrame(m_dialogueOverlay);
    dlgCard->setFixedWidth(680);
    dlgCard->setStyleSheet(panelCardStyle());
    auto* dlgLayout = new QVBoxLayout(dlgCard);
    dlgLayout->setContentsMargins(20, 18, 20, 18);
    dlgLayout->setSpacing(10);

    m_dialogueSpeakerLabel = new QLabel(dlgCard);
    m_dialogueSpeakerLabel->setStyleSheet(QStringLiteral("font-size: 18px; font-weight: bold; color: #f6d57a;"));
    dlgLayout->addWidget(m_dialogueSpeakerLabel);

    m_dialogueResponseLabel = new QLabel(dlgCard);
    m_dialogueResponseLabel->setWordWrap(true);
    m_dialogueResponseLabel->setMinimumHeight(60);
    m_dialogueResponseLabel->setStyleSheet(QStringLiteral("font-size: 14px;"));
    dlgLayout->addWidget(m_dialogueResponseLabel);

    m_dialogueTopicList = new QListWidget(dlgCard);
    m_dialogueTopicList->setMinimumHeight(140);
    connect(m_dialogueTopicList, &QListWidget::itemActivated, this, [this](QListWidgetItem* item) {
        if (!item) return;
        const int idx = item->data(Qt::UserRole).toInt();
        const GameRuntimeState::DialogueResponseView resp = m_runtime->selectDialogueTopic(idx);
        if (resp.ok)
            m_dialogueResponseLabel->setText(resp.responseText);
        refreshDialogueOverlay();
    });
    dlgLayout->addWidget(m_dialogueTopicList);

    auto* goodbyeBtn = new QPushButton(tr("Goodbye (Esc)"), dlgCard);
    connect(goodbyeBtn, &QPushButton::clicked, this, [this]() {
        m_runtime->closeDialogue();
        setOverlayMode(OverlayMode::Playing);
        setPointerLocked(true);
    });
    dlgLayout->addWidget(goodbyeBtn, 0, Qt::AlignRight);

    dlgOuter->addWidget(dlgCard, 0, Qt::AlignCenter);
    dlgOuter->addStretch(1);

    // 5. Inventory & Journal Overlay
    m_invJournalOverlay = new QWidget(m_viewport);
    m_invJournalOverlay->setStyleSheet(QStringLiteral("background-color: rgba(8, 10, 14, 170);"));
    auto* ijOuter = new QVBoxLayout(m_invJournalOverlay);
    ijOuter->addStretch(1);
    auto* ijCard = new QFrame(m_invJournalOverlay);
    ijCard->setFixedSize(700, 460);
    ijCard->setStyleSheet(panelCardStyle());
    auto* ijLayout = new QVBoxLayout(ijCard);
    ijLayout->setContentsMargins(18, 18, 18, 18);
    ijLayout->setSpacing(10);

    m_invJournalTabs = new QTabWidget(ijCard);

    // Inventory Tab
    auto* invTab = new QWidget(m_invJournalTabs);
    auto* invTabLayout = new QHBoxLayout(invTab);
    auto* invLeft = new QVBoxLayout();
    invLeft->addWidget(new QLabel(tr("Inventory (double-click to Equip / Use):"), invTab));
    m_inventoryList = new QListWidget(invTab);
    connect(m_inventoryList, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* item) {
        if (!item) return;
        m_runtime->useItem(item->data(Qt::UserRole).toString());
        refreshInventoryJournalOverlay();
        syncHud();
    });
    invLeft->addWidget(m_inventoryList);
    auto* useBtn = new QPushButton(tr("Equip / Use Selected"), invTab);
    connect(useBtn, &QPushButton::clicked, this, [this]() {
        if (auto* item = m_inventoryList->currentItem())
        {
            m_runtime->useItem(item->data(Qt::UserRole).toString());
            refreshInventoryJournalOverlay();
            syncHud();
        }
    });
    invLeft->addWidget(useBtn);
    invTabLayout->addLayout(invLeft, 2);

    auto* invRight = new QVBoxLayout();
    invRight->addWidget(new QLabel(tr("Spells (double-click to Ready):"), invTab));
    m_spellList = new QListWidget(invTab);
    connect(m_spellList, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* item) {
        if (!item) return;
        m_runtime->selectSpell(item->data(Qt::UserRole).toString());
        refreshInventoryJournalOverlay();
        syncHud();
    });
    invRight->addWidget(m_spellList);
    invTabLayout->addLayout(invRight, 1);
    m_invJournalTabs->addTab(invTab, tr("Inventory & Spells"));

    // Journal Tab
    auto* journalTab = new QWidget(m_invJournalTabs);
    auto* journalLayout = new QVBoxLayout(journalTab);
    m_questList = new QListWidget(journalTab);
    journalLayout->addWidget(m_questList);
    m_invJournalTabs->addTab(journalTab, tr("Quest Journal"));

    ijLayout->addWidget(m_invJournalTabs);

    auto* closeIjBtn = new QPushButton(tr("Close (Tab / Esc)"), ijCard);
    connect(closeIjBtn, &QPushButton::clicked, this, [this]() {
        setOverlayMode(OverlayMode::Playing);
        setPointerLocked(true);
    });
    ijLayout->addWidget(closeIjBtn, 0, Qt::AlignRight);

    ijOuter->addWidget(ijCard, 0, Qt::AlignCenter);
    ijOuter->addStretch(1);

    setOverlayMode(OverlayMode::TitleScreen);
    layoutOverlays();
}

void GamePlayerWindow::setShowTitleScreenOnStart(bool show)
{
    m_showTitleOnStart = show;
}

bool GamePlayerWindow::startFromGameJson(const QString& gameJsonPath,
                                           QString* errorOut,
                                           const GameOwnershipGuard::InstallScannerFn& customScanner)
{
    if (!m_runtime->loadFromGameJson(gameJsonPath, errorOut, customScanner))
        return false;

    // Read optional presentation & control defaults from game.json
    m_splashPath.clear();
    QFile f(gameJsonPath);
    if (f.open(QIODevice::ReadOnly))
    {
        QJsonParseError err{};
        const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
        if (err.error == QJsonParseError::NoError && doc.isObject())
        {
            const QJsonObject root = doc.object();
            if (root.contains(QStringLiteral("genre")))
                m_runtime->setGenreMode(root.value(QStringLiteral("genre")).toString());

            if (root.contains(QStringLiteral("mouseSensitivity")))
            {
                m_mouseSensitivity = qBound(0.02f,
                    static_cast<float>(root.value(QStringLiteral("mouseSensitivity")).toDouble(0.16)),
                    0.60f);
                if (m_sensitivitySlider)
                    m_sensitivitySlider->setValue(qRound(m_mouseSensitivity * 100.0f));
                if (m_sensitivityValueLabel)
                    m_sensitivityValueLabel->setText(QString::number(m_mouseSensitivity, 'f', 2));
            }
            if (root.contains(QStringLiteral("volume")))
            {
                m_volume = qBound(0.0f,
                    static_cast<float>(root.value(QStringLiteral("volume")).toDouble(0.8)),
                    1.0f);
                if (m_volumeSlider)
                    m_volumeSlider->setValue(qRound(m_volume * 100.0f));
                if (m_volumeValueLabel)
                    m_volumeValueLabel->setText(QStringLiteral("%1%").arg(qRound(m_volume * 100.0f)));
            }

            const QString splashRel = root.value(QStringLiteral("splash")).toString().trimmed();
            if (!splashRel.isEmpty())
            {
                const QDir baseDir = QFileInfo(gameJsonPath).absoluteDir();
                const QString resolved = QFileInfo(splashRel).isAbsolute()
                    ? splashRel
                    : baseDir.filePath(splashRel);
                if (QFileInfo::exists(resolved))
                    m_splashPath = resolved;
            }
        }
    }

    if (m_titleSplashLabel)
    {
        if (!m_splashPath.isEmpty())
        {
            QPixmap px(m_splashPath);
            if (!px.isNull())
            {
                m_titleSplashLabel->setPixmap(px);
                m_titleSplashLabel->setVisible(true);
                m_titleSplashLabel->lower();
            }
            else
            {
                m_titleSplashLabel->setVisible(false);
            }
        }
        else
        {
            m_titleSplashLabel->setVisible(false);
        }
    }

    setWindowTitle(m_runtime->gameTitle());
    m_titleHeading->setText(m_runtime->gameTitle());
    const QString genreTag = m_runtime->genreMode().toUpper();
    m_titleSubheading->setText(QStringLiteral("[%1] Cell: %2").arg(genreTag, m_runtime->currentCellName()));
    m_titleContinueBtn->setEnabled(QFileInfo::exists(quickSavePath()));

    applyGenreAtmosphere();
    syncViewportFromCell();
    syncHud();
    setOverlayMode(m_showTitleOnStart ? OverlayMode::TitleScreen : OverlayMode::Playing);
    if (!m_showTitleOnStart)
        setPointerLocked(true);
    m_tickTimer->start();
    return true;
}

bool GamePlayerWindow::startFromPlugin(const QString& pluginPath,
                                       const QString& dataDir,
                                       const QString& startCell,
                                       const QString& retailFallbackDataDir,
                                       QString* errorOut)
{
    if (!m_runtime->loadPlugin(pluginPath, dataDir, startCell, errorOut, retailFallbackDataDir))
        return false;

    setWindowTitle(m_runtime->gameTitle());
    m_titleHeading->setText(m_runtime->gameTitle());
    m_titleSubheading->setText(QStringLiteral("Cell: %1").arg(m_runtime->currentCellName()));
    m_titleContinueBtn->setEnabled(QFileInfo::exists(quickSavePath()));

    applyGenreAtmosphere();
    syncViewportFromCell();
    syncHud();
    setOverlayMode(m_showTitleOnStart ? OverlayMode::TitleScreen : OverlayMode::Playing);
    if (!m_showTitleOnStart)
        setPointerLocked(true);
    m_tickTimer->start();
    return true;
}

void GamePlayerWindow::applyGenreAtmosphere()
{
    if (!m_viewport)
        return;

    const QString genre = m_runtime->genreMode();
    m_viewport->setSkyEnabled(true);
    if (genre == QLatin1String("shooter"))
    {
        // Cool slate-steel sci-fi / tactical key lighting with readable ambient fill
        m_viewport->setTimeOfDay(NifViewportWidget::TimeOfDay::Night);
        m_viewport->setCellLighting(QVector3D(0.42f, 0.48f, 0.56f),
                                    QVector3D(0.86f, 0.92f, 1.00f),
                                    QVector3D(-0.35f, 0.85f, 0.45f));
    }
    else if (genre == QLatin1String("hybrid"))
    {
        // Warm amber-dusk frontier palette
        m_viewport->setTimeOfDay(NifViewportWidget::TimeOfDay::Sunset);
        m_viewport->setCellLighting(QVector3D(0.48f, 0.44f, 0.46f),
                                    QVector3D(1.00f, 0.78f, 0.58f),
                                    QVector3D(0.70f, 0.45f, 0.42f));
    }
    else
    {
        // Warm sunlit fantasy RPG golden-hour palette
        m_viewport->setTimeOfDay(NifViewportWidget::TimeOfDay::Morning);
        m_viewport->setCellLighting(QVector3D(0.56f, 0.53f, 0.48f),
                                    QVector3D(1.00f, 0.90f, 0.74f),
                                    QVector3D(-0.45f, 0.70f, 0.55f));
    }
}

void GamePlayerWindow::syncViewportFromCell()
{
    m_viewport->setDataDir(m_runtime->dataDir());

    QVector<ViewportCellRef> refs;
    const auto& cellRefs = m_runtime->currentCellRefs();
    refs.reserve(cellRefs.size());
    for (int i = 0; i < cellRefs.size(); ++i)
    {
        const GameRuntimeState::CellWorldRef& cr = cellRefs[i];
        ViewportCellRef vr;
        vr.formId = cr.formId;
        vr.baseFormId = cr.baseFormId;
        vr.dataIndex = i;
        vr.position = cr.position;
        vr.rotX = cr.rotation.x();
        vr.rotY = cr.rotation.y();
        vr.rotZ = cr.rotation.z();
        vr.scale = cr.scale;
        vr.enabled = cr.visible;
        const QString resolved = m_runtime->resolveAssetPath(cr.modelPath);
        vr.modelPath = resolved.isEmpty() ? cr.modelPath : resolved;
        refs.append(vr);
    }

    m_viewport->setCellReferences(refs);
    m_viewport->setFirstPersonPose(m_runtime->playerEyePosition(),
                                   m_runtime->playerYaw(),
                                   qBound(-89.0f, m_runtime->playerPitch() + m_runtime->recoilPitchOffset(), 89.0f));
}

void GamePlayerWindow::onCellChanged(const QString& cellEditorId)
{
    Q_UNUSED(cellEditorId);
    syncViewportFromCell();
    syncHud();
}

void GamePlayerWindow::onRefVisibilityChanged(quint32 formId, bool visible)
{
    m_viewport->setCellRefVisible(formId, visible);
}

void GamePlayerWindow::onRefTransformChanged(quint32 formId, const QVector3D& position, const QVector3D& rotation)
{
    m_viewport->setCellRefTransform(formId, position, rotation);
}

void GamePlayerWindow::onSimulationTick()
{
    if (!m_runtime->isLoaded())
        return;

    if (m_overlayMode == OverlayMode::Playing)
    {
        updateMovementVector();
        m_runtime->tick(1.0f / 60.0f);
    }

    m_viewport->setFirstPersonPose(m_runtime->playerEyePosition(),
                                   m_runtime->playerYaw(),
                                   qBound(-89.0f, m_runtime->playerPitch() + m_runtime->recoilPitchOffset(), 89.0f));

    QVector<NifViewportWidget::TracerBeam> beams;
    const auto& rtBeams = m_runtime->activeTracerBeams();
    beams.reserve(rtBeams.size());
    for (const auto& b : rtBeams)
        beams.append({ b.start, b.end, b.color });
    m_viewport->setTracerBeams(beams);

    for (const auto& cue : m_runtime->takePendingAudioCues())
    {
        if (!cue.resolvedFile.isEmpty())
            playWaveFile(cue.resolvedFile);
    }

    syncHud();
}

void GamePlayerWindow::syncHud()
{
    const auto& st = m_runtime->playerStats();
    m_healthBar->setMaximum(qMax(1, qRound(st.maxHealth)));
    m_healthBar->setValue(qBound(0, qRound(st.health), m_healthBar->maximum()));
    m_healthBar->setFormat(QStringLiteral("HP %1 / %2").arg(qRound(st.health)).arg(qRound(st.maxHealth)));

    m_magickaBar->setMaximum(qMax(1, qRound(st.maxMagicka)));
    m_magickaBar->setValue(qBound(0, qRound(st.magicka), m_magickaBar->maximum()));
    m_magickaBar->setFormat(QStringLiteral("MP %1 / %2").arg(qRound(st.magicka)).arg(qRound(st.maxMagicka)));

    m_staminaBar->setMaximum(qMax(1, qRound(st.maxStamina)));
    m_staminaBar->setValue(qBound(0, qRound(st.stamina), m_staminaBar->maximum()));
    m_staminaBar->setFormat(QStringLiteral("SP %1 / %2").arg(qRound(st.stamina)).arg(qRound(st.maxStamina)));

    const QString weapText = m_runtime->equippedWeaponId().isEmpty() ? QStringLiteral("Fists") : m_runtime->equippedWeaponId();
    const QString spellText = m_runtime->equippedSpellId().isEmpty() ? QStringLiteral("None") : m_runtime->equippedSpellId();
    m_equipLabel->setText(QStringLiteral("Weapon: %1 | Spell: %2 | Armor: %3")
                              .arg(weapText, spellText)
                              .arg(qRound(st.armorRating)));

    const QString genre = m_runtime->genreMode();
    const bool isShooterHud = (genre == QLatin1String("shooter") || genre == QLatin1String("hybrid"));

    if (isShooterHud)
    {
        if (m_runtime->isReloading())
        {
            const int pct = qRound(m_runtime->reloadProgress() * 100.0f);
            m_genreStatusLabel->setText(QStringLiteral("RELOADING... %1%").arg(pct));
        }
        else
        {
            m_genreStatusLabel->setText(QStringLiteral("AMMO %1 / %2  [R] Reload")
                                            .arg(m_runtime->ammoInMagazine())
                                            .arg(m_runtime->magazineSize()));
        }

        if (m_runtime->hitMarkerRemaining() > 0.0f)
        {
            m_crosshairLabel->setText(QStringLiteral("X"));
            m_crosshairLabel->setStyleSheet(QStringLiteral("color: #ff4b4b; font-size: 22px; font-weight: bold;"));
        }
        else
        {
            m_crosshairLabel->setText(QStringLiteral("+"));
            m_crosshairLabel->setStyleSheet(QStringLiteral("color: rgba(255, 255, 255, 230); font-size: 22px; font-weight: bold;"));
        }

        if (m_controlsHintLabel)
        {
            m_controlsHintLabel->setText(
                tr("WASD Move | Shift Sprint | Space Jump | LMB Fire | R Reload | E Interact | Tab Inv | F5/F9 Save/Load | Esc Pause"));
        }
    }
    else
    {
        m_genreStatusLabel->setText(QStringLiteral("Lv %1 | XP %2 / %3")
                                        .arg(st.level)
                                        .arg(m_runtime->playerXp())
                                        .arg(m_runtime->xpToNextLevel()));
        m_crosshairLabel->setText(QStringLiteral("\u00B7"));
        m_crosshairLabel->setStyleSheet(QStringLiteral("color: rgba(246, 213, 122, 200); font-size: 24px; font-weight: bold;"));

        if (m_controlsHintLabel)
        {
            m_controlsHintLabel->setText(
                tr("WASD Move | Shift Sprint | Space Jump | LMB Attack | RMB/Q Spell | E Interact | Tab Inv/Journal | F5/F9 Save/Load | Esc Pause"));
        }
    }

    const GameRuntimeState::QuestView aq = m_runtime->activeQuest();
    if (!aq.name.isEmpty())
    {
        m_questLabel->setVisible(true);
        m_questLabel->setText(QStringLiteral("<b>%1</b> (Stage %2)<br>%3")
                                  .arg(aq.name.toHtmlEscaped())
                                  .arg(aq.currentStage)
                                  .arg(aq.objectiveText.toHtmlEscaped()));
    }
    else
    {
        m_questLabel->setVisible(false);
    }

    const QString prompt = (m_overlayMode == OverlayMode::Playing)
        ? m_runtime->interactionPrompt()
        : QString();
    m_promptLabel->setText(prompt);
    m_promptLabel->setVisible(!prompt.isEmpty());

    const auto notifs = m_runtime->hudNotifications();
    if (notifs.isEmpty())
    {
        m_notifLabel->setVisible(false);
    }
    else
    {
        QStringList lines;
        for (const auto& n : notifs)
            lines.append(n.text);
        m_notifLabel->setText(lines.join(QLatin1Char('\n')));
        m_notifLabel->setVisible(true);
    }
}

void GamePlayerWindow::setOverlayMode(OverlayMode mode)
{
    m_overlayMode = mode;
    m_hudOverlay->setVisible(mode == OverlayMode::Playing);
    m_titleOverlay->setVisible(mode == OverlayMode::TitleScreen);
    m_pauseOverlay->setVisible(mode == OverlayMode::PauseMenu);
    m_dialogueOverlay->setVisible(mode == OverlayMode::Dialogue);
    m_invJournalOverlay->setVisible(mode == OverlayMode::InventoryJournal);

    if (mode != OverlayMode::Playing)
    {
        setPointerLocked(false);
        m_pressedKeys.clear();
        m_runtime->setMovementInput(0.0f, 0.0f, false, false);
    }
    layoutOverlays();
}

void GamePlayerWindow::layoutOverlays()
{
    if (!m_viewport)
        return;
    const QRect r = m_viewport->rect();
    m_hudOverlay->setGeometry(r);
    m_titleOverlay->setGeometry(r);
    if (m_titleSplashLabel)
        m_titleSplashLabel->setGeometry(r);
    m_pauseOverlay->setGeometry(r);
    m_dialogueOverlay->setGeometry(r);
    m_invJournalOverlay->setGeometry(r);
}

void GamePlayerWindow::resizeEvent(QResizeEvent* event)
{
    QMainWindow::resizeEvent(event);
    layoutOverlays();
}

void GamePlayerWindow::showEvent(QShowEvent* event)
{
    QMainWindow::showEvent(event);
    layoutOverlays();
    if (m_pointerLocked && m_overlayMode == OverlayMode::Playing)
        setPointerLocked(true);
}

void GamePlayerWindow::closeEvent(QCloseEvent* event)
{
    setPointerLocked(false);
    QMainWindow::closeEvent(event);
}

bool GamePlayerWindow::event(QEvent* event)
{
    const bool handled = QMainWindow::event(event);
    if (event && event->type() == QEvent::WindowActivate)
    {
        if (m_pointerLocked && m_overlayMode == OverlayMode::Playing)
            setPointerLocked(true);
    }
    return handled;
}

void GamePlayerWindow::setPointerLocked(bool locked)
{
    m_pointerLocked = locked;
    QWidget* target = m_viewport->viewportChild() ? static_cast<QWidget*>(m_viewport->viewportChild()) : static_cast<QWidget*>(m_viewport);
    if (locked && target && isVisible() && isActiveWindow())
    {
        target->setCursor(Qt::BlankCursor);
        if (!target->hasFocus())
            target->setFocus();
        m_lastCenterGlobal = target->mapToGlobal(target->rect().center());
        m_ignoringWarpMove = true;
        QCursor::setPos(m_lastCenterGlobal);
        m_ignoringWarpMove = false;
    }
    else if (target)
    {
        target->unsetCursor();
    }
}

void GamePlayerWindow::updateMovementVector()
{
    float fwd = 0.0f;
    float strafe = 0.0f;
    if (m_pressedKeys.contains(Qt::Key_W) || m_pressedKeys.contains(Qt::Key_Up)) fwd += 1.0f;
    if (m_pressedKeys.contains(Qt::Key_S) || m_pressedKeys.contains(Qt::Key_Down)) fwd -= 1.0f;
    if (m_pressedKeys.contains(Qt::Key_D) || m_pressedKeys.contains(Qt::Key_Right)) strafe += 1.0f;
    if (m_pressedKeys.contains(Qt::Key_A) || m_pressedKeys.contains(Qt::Key_Left)) strafe -= 1.0f;
    const bool sprint = m_pressedKeys.contains(Qt::Key_Shift);
    m_runtime->setMovementInput(fwd, strafe, sprint, false);
}

bool GamePlayerWindow::handleViewportEvent(QEvent* event)
{
    if (!event)
        return false;

    const QEvent::Type t = event->type();

    if (t == QEvent::WindowActivate)
    {
        if (m_pointerLocked && m_overlayMode == OverlayMode::Playing)
            setPointerLocked(true);
        return false;
    }

    if (t == QEvent::FocusOut)
    {
        m_pressedKeys.clear();
        m_runtime->setMovementInput(0.0f, 0.0f, false, false);
        if (m_pointerLocked)
            setPointerLocked(false);
        return false;
    }

    if (m_overlayMode != OverlayMode::Playing)
    {
        if (t == QEvent::KeyPress)
        {
            auto* ke = static_cast<QKeyEvent*>(event);
            if (ke->key() == Qt::Key_Escape)
            {
                if (m_overlayMode == OverlayMode::Dialogue)
                {
                    m_runtime->closeDialogue();
                    setOverlayMode(OverlayMode::Playing);
                    setPointerLocked(true);
                    return true;
                }
                if (m_overlayMode == OverlayMode::InventoryJournal || m_overlayMode == OverlayMode::PauseMenu)
                {
                    setOverlayMode(OverlayMode::Playing);
                    setPointerLocked(true);
                    return true;
                }
            }
            if ((ke->key() == Qt::Key_Tab || ke->key() == Qt::Key_J) && m_overlayMode == OverlayMode::InventoryJournal)
            {
                setOverlayMode(OverlayMode::Playing);
                setPointerLocked(true);
                return true;
            }
        }
        return false;
    }

    if (t == QEvent::MouseButtonPress)
    {
        auto* me = static_cast<QMouseEvent*>(event);
        if (!m_pointerLocked)
            setPointerLocked(true);

        if (me->button() == Qt::LeftButton)
            m_runtime->attackPrimary();
        else if (me->button() == Qt::RightButton)
            m_runtime->castEquippedSpell();
        return true;
    }

    if (t == QEvent::MouseMove)
    {
        if (!m_pointerLocked || m_ignoringWarpMove)
            return true;
        auto* me = static_cast<QMouseEvent*>(event);
        const QPoint gp = me->globalPosition().toPoint();
        const QPoint delta = gp - m_lastCenterGlobal;
        if (delta.x() != 0 || delta.y() != 0)
        {
            m_runtime->addLookDelta(static_cast<float>(delta.x()) * m_mouseSensitivity,
                                    -static_cast<float>(delta.y()) * m_mouseSensitivity);
            QWidget* target = m_viewport->viewportChild()
                ? static_cast<QWidget*>(m_viewport->viewportChild())
                : static_cast<QWidget*>(m_viewport);
            m_lastCenterGlobal = target->mapToGlobal(target->rect().center());
            m_ignoringWarpMove = true;
            QCursor::setPos(m_lastCenterGlobal);
            m_ignoringWarpMove = false;
        }
        return true;
    }

    if (t == QEvent::MouseButtonRelease || t == QEvent::MouseButtonDblClick || t == QEvent::Wheel)
        return true;

    if (t == QEvent::KeyPress)
    {
        auto* ke = static_cast<QKeyEvent*>(event);
        const int key = ke->key();
        if (ke->isAutoRepeat())
            return true;

        if (key == Qt::Key_Escape)
        {
            setOverlayMode(OverlayMode::PauseMenu);
            return true;
        }
        if (key == Qt::Key_Tab)
        {
            refreshInventoryJournalOverlay();
            m_invJournalTabs->setCurrentIndex(0);
            setOverlayMode(OverlayMode::InventoryJournal);
            return true;
        }
        if (key == Qt::Key_J)
        {
            refreshInventoryJournalOverlay();
            m_invJournalTabs->setCurrentIndex(1);
            setOverlayMode(OverlayMode::InventoryJournal);
            return true;
        }
        if (key == Qt::Key_E)
        {
            const auto res = m_runtime->activateNearest();
            if (res.dialogueStarted)
            {
                refreshDialogueOverlay();
                setOverlayMode(OverlayMode::Dialogue);
            }
            return true;
        }
        if (key == Qt::Key_Q)
        {
            m_runtime->castEquippedSpell();
            return true;
        }
        if (key == Qt::Key_R)
        {
            m_runtime->startReload();
            return true;
        }
        if (key == Qt::Key_F5)
        {
            performQuickSave();
            return true;
        }
        if (key == Qt::Key_F9)
        {
            performQuickLoad();
            return true;
        }
        if (key >= Qt::Key_1 && key <= Qt::Key_9)
        {
            m_runtime->selectQuickslot(key - Qt::Key_0);
            return true;
        }
        if (key == Qt::Key_Space)
        {
            m_runtime->setMovementInput(0.0f, 0.0f, m_pressedKeys.contains(Qt::Key_Shift), true);
            updateMovementVector();
            return true;
        }

        m_pressedKeys.insert(key);
        updateMovementVector();
        return true;
    }

    if (t == QEvent::KeyRelease)
    {
        auto* ke = static_cast<QKeyEvent*>(event);
        if (!ke->isAutoRepeat())
        {
            m_pressedKeys.remove(ke->key());
            updateMovementVector();
        }
        return true;
    }

    return false;
}

void GamePlayerWindow::refreshDialogueOverlay()
{
    m_dialogueSpeakerLabel->setText(m_runtime->activeDialogueSpeakerName());
    if (m_runtime->lastDialogueResponseText().isEmpty())
        m_dialogueResponseLabel->setText(tr("Choose a topic below:"));
    else
        m_dialogueResponseLabel->setText(m_runtime->lastDialogueResponseText());

    m_dialogueTopicList->clear();
    const auto topics = m_runtime->availableDialogueTopics();
    for (const auto& t : topics)
    {
        auto* item = new QListWidgetItem(t.topicText, m_dialogueTopicList);
        item->setData(Qt::UserRole, t.index);
    }
}

void GamePlayerWindow::refreshInventoryJournalOverlay()
{
    m_inventoryList->clear();
    for (const auto& inv : m_runtime->inventory())
    {
        QString label = QStringLiteral("[%1] %2 x%3").arg(inv.kind, inv.name).arg(inv.count);
        if (inv.equipped)
            label += QStringLiteral(" [Equipped]");
        if (inv.kind == QLatin1String("WEAP"))
            label += QStringLiteral(" (DMG %1)").arg(qRound(inv.damage));
        else if (inv.kind == QLatin1String("ARMO"))
            label += QStringLiteral(" (AR %1)").arg(qRound(inv.armorRating));
        auto* item = new QListWidgetItem(label, m_inventoryList);
        item->setData(Qt::UserRole, inv.editorId);
    }

    m_spellList->clear();
    for (const auto& sp : m_runtime->knownSpells())
    {
        QString label = QStringLiteral("%1 (%2 MP)").arg(sp.name).arg(qRound(sp.magickaCost));
        if (sp.editorId.compare(m_runtime->equippedSpellId(), Qt::CaseInsensitive) == 0)
            label += QStringLiteral(" [Active]");
        auto* item = new QListWidgetItem(label, m_spellList);
        item->setData(Qt::UserRole, sp.editorId);
    }

    m_questList->clear();
    for (const auto& q : m_runtime->quests())
    {
        const QString status = q.completed ? QStringLiteral("Completed") : QStringLiteral("Stage %1").arg(q.currentStage);
        const QString text = QStringLiteral("%1 [%2]\n  %3").arg(q.name, status, q.objectiveText);
        new QListWidgetItem(text, m_questList);
    }
}

QString GamePlayerWindow::quickSavePath() const
{
    const QString base = m_runtime->dataDir().isEmpty()
        ? QDir::current().filePath(QStringLiteral("Data"))
        : m_runtime->dataDir();
    return QDir(base).filePath(QStringLiteral("Saves/quicksave.json"));
}

void GamePlayerWindow::performQuickSave()
{
    QString err;
    const QString path = quickSavePath();
    if (m_runtime->saveToJson(path, &err))
    {
        m_runtime->showMessage(QStringLiteral("Saved to %1").arg(QFileInfo(path).fileName()));
        m_titleContinueBtn->setEnabled(true);
    }
    else
    {
        m_runtime->showMessage(QStringLiteral("Save failed: %1").arg(err));
    }
    syncHud();
}

void GamePlayerWindow::performQuickLoad()
{
    const QString path = quickSavePath();
    if (!QFileInfo::exists(path))
    {
        m_runtime->showMessage(QStringLiteral("No quick save found."));
        syncHud();
        return;
    }
    QString err;
    if (m_runtime->loadFromJson(path, &err))
    {
        applyGenreAtmosphere();
        syncViewportFromCell();
    }
    else
        m_runtime->showMessage(QStringLiteral("Load failed: %1").arg(err));
    syncHud();
}

void GamePlayerWindow::playWaveFile(const QString& wavPath)
{
    if (!m_wavePlayer || !m_wavePlayer->isAvailable() || wavPath.isEmpty() || !QFileInfo::exists(wavPath))
        return;
    if (m_volume <= 0.001f)
        return;
    QVector<float> samples;
    int sampleRate = 0;
    if (decodeWavFile(wavPath, samples, sampleRate))
    {
        if (m_volume < 0.999f)
        {
            for (float& s : samples)
                s *= m_volume;
        }
        if (m_wavePlayer->load(samples, sampleRate))
            m_wavePlayer->play();
    }
}
