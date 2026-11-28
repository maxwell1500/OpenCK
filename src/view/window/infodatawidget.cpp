#include "infodatawidget.hpp"
#include "../libs/files/esm/inforecord.hpp"
#include "../libs/files/audio/fuzparser.hpp"
#include "../libs/files/audio/fuzwriter.hpp"
#include "../libs/components/formcomponents.hpp"
#include "../../model/tools/audiopipelinetools.hpp"
#include "papyruscompiler.hpp"
#include "voicepreview.hpp"
#include "logger.hpp"

#include <QComboBox>
#include <QDir>
#include <QDateTime>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTextStream>
#include <QVBoxLayout>

#ifdef _WIN32
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#  include <mmsystem.h>
#  pragma comment(lib, "winmm.lib")
#endif

namespace openck {

namespace {

// Editable combo for a condition function. The displayed text is a
// CtdaCondition::functionName label; the authoritative value is recovered via
// CtdaCondition::functionIdForName, so an arbitrary function index round-trips
// exactly instead of collapsing to 0.
QComboBox* makeFunctionCombo(QWidget* parent)
{
    auto* combo = new QComboBox(parent);
    combo->setEditable(true);
    return combo;
}

const QStringList& comparisonOperators()
{
    static const QStringList o = {
        QStringLiteral("=="),
        QStringLiteral("!="),
        QStringLiteral(">"),
        QStringLiteral("<"),
        QStringLiteral(">="),
        QStringLiteral("<=")
    };
    return o;
}

} // namespace

InfoDataWidget::InfoDataWidget(void* recordPtr, FormComponents* components,
                               QWidget* parent)
    : QWidget(parent)
    , m_recordPtr(recordPtr)
    , m_condTable(nullptr)
    , m_voiceEdit(nullptr)
    , m_fragmentEdit(nullptr)
{
    auto* mainLayout = new QVBoxLayout(this);

    if (!m_recordPtr)
    {
        mainLayout->addWidget(new QLabel(QStringLiteral("No record data available"), this));
        return;
    }

    auto* rec = static_cast<InfoRecord*>(m_recordPtr);

    auto* infoGroup = new QGroupBox(QStringLiteral("Info Data"), this);
    auto* infoForm = new QFormLayout(infoGroup);

    auto* responseEdit = new QLineEdit(infoGroup);
    responseEdit->setText(rec->responseText);
    infoForm->addRow(QStringLiteral("Response Text:"), responseEdit);
    connect(responseEdit, &QLineEdit::textChanged, this,
        [rec](const QString& t) { rec->responseText = t; });

    auto* targetEdit = new QLineEdit(infoGroup);
    targetEdit->setText(QStringLiteral("0x%1").arg(rec->targetId, 8, 16, QChar('0')));
    infoForm->addRow(QStringLiteral("Target ID:"), targetEdit);
    connect(targetEdit, &QLineEdit::editingFinished, this,
        [rec, targetEdit]() {
            bool ok = false;
            quint32 v = targetEdit->text().toUInt(&ok, 16);
            if (ok) rec->targetId = v;
            else    targetEdit->setText(QStringLiteral("0x%1").arg(rec->targetId, 8, 16, QChar('0')));
        });

    mainLayout->addWidget(infoGroup);

    // --- 9.4 Conditional response editing ---
    auto* condGroup = new QGroupBox(QStringLiteral("Conditions"), this);
    auto* condLayout = new QVBoxLayout(condGroup);

    m_condTable = new QTableWidget(0, 4, condGroup);
    m_condTable->setHorizontalHeaderLabels(
        QStringList() << QStringLiteral("Function")
                      << QStringLiteral("Operator")
                      << QStringLiteral("Value")
                      << QStringLiteral("AND/OR"));
    m_condTable->horizontalHeader()->setStretchLastSection(true);
    m_condTable->verticalHeader()->setVisible(false);
    condLayout->addWidget(m_condTable);

    auto* condBtnLayout = new QHBoxLayout();
    auto* addCondBtn = new QPushButton(QStringLiteral("Add"), condGroup);
    auto* removeCondBtn = new QPushButton(QStringLiteral("Remove"), condGroup);
    condBtnLayout->addWidget(addCondBtn);
    condBtnLayout->addWidget(removeCondBtn);
    condBtnLayout->addStretch();
    condLayout->addLayout(condBtnLayout);
    mainLayout->addWidget(condGroup);

    populateConditions();

    connect(addCondBtn, &QPushButton::clicked, this, &InfoDataWidget::onAddCondition);
    connect(removeCondBtn, &QPushButton::clicked, this, &InfoDataWidget::onRemoveCondition);
    connect(m_condTable, &QTableWidget::cellChanged, this, &InfoDataWidget::onConditionChanged);

    // --- 9.5 Voice file association ---
    auto* voiceGroup = new QGroupBox(QStringLiteral("Voice File"), this);
    auto* voiceLayout = new QVBoxLayout(voiceGroup);

    auto* voiceRow = new QHBoxLayout();
    m_voiceEdit = new QLineEdit(voiceGroup);
    m_voiceEdit->setText(rec->voiceFile);
    voiceRow->addWidget(m_voiceEdit, 1);
    auto* browseBtn = new QPushButton(QStringLiteral("Browse..."), voiceGroup);
    auto* playBtn = new QPushButton(QStringLiteral("Play"), voiceGroup);
    auto* recordBtn = new QPushButton(QStringLiteral("Record"), voiceGroup);
    auto* lipBtn = new QPushButton(QStringLiteral("Generate LipSync..."), voiceGroup);
    auto* fuzBtn = new QPushButton(QStringLiteral("Package .fuz..."), voiceGroup);
    lipBtn->setToolTip(QStringLiteral(
        "Run the Creation Kit's LipGenerator on the WAV + response text "
        "against a FaceFX actor to produce a lip animation"));
    fuzBtn->setToolTip(QStringLiteral(
        "Package the WAV plus its lip animation into a .fuz voice archive"));
    recordBtn->setToolTip(QStringLiteral("Voice recording is not yet implemented"));
    recordBtn->setEnabled(false);
    voiceRow->addWidget(browseBtn);
    voiceRow->addWidget(playBtn);
    voiceRow->addWidget(recordBtn);
    voiceRow->addWidget(lipBtn);
    voiceRow->addWidget(fuzBtn);
    voiceLayout->addLayout(voiceRow);

    mainLayout->addWidget(voiceGroup);

    connect(m_voiceEdit, &QLineEdit::textChanged, this,
        [rec](const QString& t) { rec->voiceFile = t; });
    connect(browseBtn, &QPushButton::clicked, this, &InfoDataWidget::onBrowseVoiceFile);
    connect(playBtn, &QPushButton::clicked, this, &InfoDataWidget::onPlayVoiceFile);
    connect(lipBtn, &QPushButton::clicked, this, &InfoDataWidget::onGenerateLipSync);
    connect(fuzBtn, &QPushButton::clicked, this, &InfoDataWidget::onPackageFuz);

    // --- Script fragment support ---
    auto* fragGroup = new QGroupBox(QStringLiteral("Script Fragment"), this);
    auto* fragLayout = new QVBoxLayout(fragGroup);
    m_fragmentEdit = new QPlainTextEdit(fragGroup);
    m_fragmentEdit->setPlainText(rec->scriptFragment);
    m_fragmentEdit->setPlaceholderText(QStringLiteral("Papyrus fragment executed when this response is selected..."));
    fragLayout->addWidget(m_fragmentEdit);

    auto* fragBtnRow = new QHBoxLayout();
    auto* compileBtn = new QPushButton(QStringLiteral("Compile Fragment"), fragGroup);
    fragBtnRow->addWidget(compileBtn);
    fragBtnRow->addStretch();
    fragLayout->addLayout(fragBtnRow);

    mainLayout->addWidget(fragGroup);

    connect(m_fragmentEdit, &QPlainTextEdit::textChanged, this,
        [this, rec]() { rec->scriptFragment = m_fragmentEdit->toPlainText(); });
    connect(compileBtn, &QPushButton::clicked, this, &InfoDataWidget::onCompileFragment);
}

InfoDataWidget::~InfoDataWidget() = default;

void InfoDataWidget::populateConditions()
{
    if (!m_recordPtr || !m_condTable) return;
    auto* rec = static_cast<InfoRecord*>(m_recordPtr);

    m_condTable->blockSignals(true);
    m_condTable->setRowCount(0);

    for (int i = 0; i < rec->conditions.size(); ++i)
    {
        const auto& c = rec->conditions.at(i);

        m_condTable->insertRow(i);

        auto* fnCombo = makeFunctionCombo(m_condTable);
        fnCombo->setEditText(CtdaCondition::functionName(c.functionId));
        m_condTable->setCellWidget(i, 0, fnCombo);
        connect(fnCombo->lineEdit(), &QLineEdit::textChanged, this,
            [this, i]() { onConditionChanged(); });

        auto* opCombo = new QComboBox(m_condTable);
        opCombo->addItems(comparisonOperators());
        int opIdx = comparisonOperators().indexOf(CtdaCondition::comparisonName(c.comparison));
        if (opIdx >= 0) opCombo->setCurrentIndex(opIdx);
        m_condTable->setCellWidget(i, 1, opCombo);
        connect(opCombo, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this, i]() { onConditionChanged(); });

        auto* valItem = new QTableWidgetItem(QString::number(c.param1));
        m_condTable->setItem(i, 2, valItem);

        auto* logicCombo = new QComboBox(m_condTable);
        logicCombo->addItem(QStringLiteral("AND"));
        logicCombo->addItem(QStringLiteral("OR"));
        logicCombo->setCurrentIndex(c.useOr() ? 1 : 0);
        m_condTable->setCellWidget(i, 3, logicCombo);
        connect(logicCombo, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this, i]() { onConditionChanged(); });
    }

    m_condTable->blockSignals(false);
}

void InfoDataWidget::syncConditionsToRecord()
{
    if (!m_recordPtr || !m_condTable) return;
    auto* rec = static_cast<InfoRecord*>(m_recordPtr);

    QVector<CtdaCondition> oldConditions = rec->conditions;
    rec->conditions.clear();
    for (int i = 0; i < m_condTable->rowCount(); ++i)
    {
        CtdaCondition c;
        if (i < oldConditions.size())
            c = oldConditions[i];

        if (auto* fn = qobject_cast<QComboBox*>(m_condTable->cellWidget(i, 0)))
        {
            quint32 fid = 0;
            if (!CtdaCondition::functionIdForName(fn->currentText(), &fid))
                fid = 0;
            c.functionId = fid;
        }
        if (auto* op = qobject_cast<QComboBox*>(m_condTable->cellWidget(i, 1)))
        {
            const QString opText = op->currentText();
            if (opText.contains("Equal", Qt::CaseInsensitive) && opText.contains("Not", Qt::CaseInsensitive))
                c.comparison = CtdaCondition::Comparison::NotEqualTo;
            else if (opText.contains("Greater") && opText.contains("Equal"))
                c.comparison = CtdaCondition::Comparison::GreaterThanOrEqualTo;
            else if (opText.contains("Greater"))
                c.comparison = CtdaCondition::Comparison::GreaterThan;
            else if (opText.contains("Less") && opText.contains("Equal"))
                c.comparison = CtdaCondition::Comparison::LessThanOrEqualTo;
            else if (opText.contains("Less"))
                c.comparison = CtdaCondition::Comparison::LessThan;
            else
                c.comparison = CtdaCondition::Comparison::EqualTo;
        }
        if (auto* valItem = m_condTable->item(i, 2))
        {
            QString v = valItem->text().trimmed();
            c.param1 = v.toUInt(nullptr, 0);
        }
        if (auto* logic = qobject_cast<QComboBox*>(m_condTable->cellWidget(i, 3)))
            c.setUseOr(logic->currentIndex() == 1);

        rec->conditions.append(c);
    }

    // Keep legacy conditionIds vector in sync (size-only mirror so save() still works).
    if (rec->conditionIds.size() != rec->conditions.size())
        rec->conditionIds.resize(rec->conditions.size());
}

void InfoDataWidget::onAddCondition()
{
    if (!m_condTable) return;
    int row = m_condTable->rowCount();
    m_condTable->blockSignals(true);
    m_condTable->insertRow(row);

    auto* fnCombo = makeFunctionCombo(m_condTable);
    fnCombo->setEditText(CtdaCondition::functionName(0));
    m_condTable->setCellWidget(row, 0, fnCombo);
    connect(fnCombo->lineEdit(), &QLineEdit::textChanged, this,
        [this]() { onConditionChanged(); });

    auto* opCombo = new QComboBox(m_condTable);
    opCombo->addItems(comparisonOperators());
    m_condTable->setCellWidget(row, 1, opCombo);
    connect(opCombo, qOverload<int>(&QComboBox::currentIndexChanged), this,
        [this]() { onConditionChanged(); });

    m_condTable->setItem(row, 2, new QTableWidgetItem(QStringLiteral("0")));

    auto* logicCombo = new QComboBox(m_condTable);
    logicCombo->addItem(QStringLiteral("AND"));
    logicCombo->addItem(QStringLiteral("OR"));
    m_condTable->setCellWidget(row, 3, logicCombo);
    connect(logicCombo, qOverload<int>(&QComboBox::currentIndexChanged), this,
        [this]() { onConditionChanged(); });

    m_condTable->blockSignals(false);
    syncConditionsToRecord();
}

void InfoDataWidget::onRemoveCondition()
{
    if (!m_condTable) return;
    int row = m_condTable->currentRow();
    if (row < 0) return;
    m_condTable->removeRow(row);
    syncConditionsToRecord();
}

void InfoDataWidget::onConditionChanged()
{
    syncConditionsToRecord();
}

void InfoDataWidget::onBrowseVoiceFile()
{
    if (!m_voiceEdit) return;
    QString startDir = m_voiceEdit->text();
    if (startDir.isEmpty()) startDir = QDir::homePath();

    QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Voice File"), startDir,
        QStringLiteral("Voice Files (*.wav *.ogg *.mp3);;All Files (*)"));
    if (!path.isEmpty())
        m_voiceEdit->setText(path);
}

void InfoDataWidget::onPlayVoiceFile()
{
    if (!m_voiceEdit) return;
    QString path = m_voiceEdit->text();
    if (path.isEmpty())
    {
        QMessageBox::information(this, QStringLiteral("Play Voice File"),
            QStringLiteral("No voice file is set."));
        return;
    }
    if (!QFile::exists(path))
    {
        QMessageBox::warning(this, QStringLiteral("Play Voice File"),
            QStringLiteral("File does not exist:\n%1").arg(path));
        return;
    }

#ifdef _WIN32
    QString playPath = path;

    // .fuz containers embed the audio as a RIFF stream. When it is plain WAV
    // it plays directly; xWMA is decoded to PCM first.
    if (path.endsWith(QStringLiteral(".fuz"), Qt::CaseInsensitive))
    {
        FuzParser fuz;
        if (!FuzParser::loadFile(path, fuz) || !fuz.hasAudio())
        {
            QMessageBox::warning(this, QStringLiteral("Play Voice File"),
                QStringLiteral("Could not read voice file:\n%1").arg(path));
            return;
        }
        if (VoicePreview::playVoiceAudio(fuz.audioData, fuz.audioFourCC, this))
            return;
        QMessageBox::warning(this, QStringLiteral("Play Voice File"),
            QStringLiteral("Could not play voice file (unsupported codec)."));
        return;
    }

    // Win32 PlaySound is async (SND_ASYNC) and supports .wav directly.
    std::wstring w = playPath.toStdWString();
    BOOL ok = PlaySoundW(w.c_str(), nullptr, SND_FILENAME | SND_ASYNC);
    if (!ok)
    {
        QMessageBox::warning(this, QStringLiteral("Play Voice File"),
            QStringLiteral("Could not play voice file (Win32 PlaySound failed)."));
    }
#else
    QMessageBox::information(this, QStringLiteral("Play Voice File"),
        QStringLiteral("Voice playback is not supported on this platform."));
#endif
}

void InfoDataWidget::onGenerateLipSync()
{
    if (!m_voiceEdit) return;
    const QString path = m_voiceEdit->text();
    if (path.isEmpty() || !path.endsWith(QStringLiteral(".wav"),
                                          Qt::CaseInsensitive)
        || !QFile::exists(path))
    {
        QMessageBox::information(this, QStringLiteral("Generate LipSync"),
            QStringLiteral("Set a local .wav voice file first (Browse...)."));
        return;
    }

    auto* rec = static_cast<InfoRecord*>(m_recordPtr);
    const QString text = rec ? rec->responseText : QString();
    if (text.trimmed().isEmpty())
    {
        QMessageBox::information(this, QStringLiteral("Generate LipSync"),
            QStringLiteral("The response text is empty; LipGenerator needs "
                           "the spoken line to analyze the phonemes."));
        return;
    }

    // Same Tools layout the SoundEditor assumes: the game install's Tools
    // directory next to the editor executable.
    const QString toolsDir = QDir::cleanPath(QCoreApplication::applicationDirPath())
        + QStringLiteral("/Tools");
    const QString lipGen = AudioPipelineTools::findTool(
        AudioPipelineTools::Tool::LipGenerator, toolsDir);
    if (lipGen.isEmpty())
    {
        QMessageBox::warning(this, QStringLiteral("Generate LipSync"),
            QStringLiteral("LipGenerator was not found under %1.\nInstall the "
                           "Creation Kit tools into that folder.").arg(toolsDir));
        return;
    }

    const QFileInfo wavInfo(path);
    const QString textPath = wavInfo.absolutePath()
        + QStringLiteral("/%1.txt").arg(wavInfo.completeBaseName());
    QFile textFile(textPath);
    if (!textFile.open(QIODevice::WriteOnly | QIODevice::Truncate))
    {
        QMessageBox::critical(this, QStringLiteral("Generate LipSync"),
            QStringLiteral("Could not write the spoken line to:\n%1").arg(textPath));
        return;
    }
    QTextStream ts(&textFile);
    ts << text;
    textFile.close();

    // Starfield ships its actors under Tools/FaceFX; the analysis file is
    // what ffxc derives from the same actor.
    const QString actor = AudioPipelineTools::facefxActorPath(
        toolsDir, QStringLiteral("StarfieldHumanMale"));
    const QString animPath = wavInfo.absolutePath()
        + QStringLiteral("/%1.ffxanim").arg(wavInfo.completeBaseName());

    const QStringList args = AudioPipelineTools::lipGeneratorArguments(
        lipGen, path, textPath, actor, actor, animPath);

    auto* process = new QProcess(this);
    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this, process, animPath](int exitCode, QProcess::ExitStatus) {
        process->deleteLater();
        if (exitCode == 0)
        {
            QMessageBox::information(this, QStringLiteral("Generate LipSync"),
                QStringLiteral("Lip animation written to:\n%1").arg(animPath));
        }
        else
        {
            QMessageBox::warning(this, QStringLiteral("Generate LipSync"),
                QStringLiteral("LipGenerator failed (exit code %1).").arg(exitCode));
        }
    });
    process->start(args.first(), args.mid(1));
    LOG_INFO(QString("InfoDataWidget: LipGenerator running for %1").arg(path));
}

void InfoDataWidget::onPackageFuz()
{
    if (!m_voiceEdit) return;
    const QString path = m_voiceEdit->text();
    if (path.isEmpty() || !QFile::exists(path))
    {
        QMessageBox::information(this, QStringLiteral("Package .fuz"),
            QStringLiteral("Set a local voice file first (Browse...)."));
        return;
    }

    QFile wav(path);
    if (!wav.open(QIODevice::ReadOnly))
    {
        QMessageBox::warning(this, QStringLiteral("Package .fuz"),
            QStringLiteral("Could not read voice file:\n%1").arg(path));
        return;
    }
    const QByteArray audio = wav.readAll();
    wav.close();

    // The lip payload defaults to the animation LipGenerator produced next
    // to the WAV; a hand-picked one is allowed too.
    const QFileInfo wavInfo(path);
    QString lipPath = wavInfo.absolutePath()
        + QStringLiteral("/%1.ffxanim").arg(wavInfo.completeBaseName());
    if (!QFile::exists(lipPath))
    {
        lipPath = QFileDialog::getOpenFileName(
            this, QStringLiteral("Lip Animation"), wavInfo.absolutePath(),
            QStringLiteral("Face Animations (*.ffxanim);;All Files (*)"));
        if (lipPath.isEmpty())
        {
            return;
        }
    }
    QFile lip(lipPath);
    if (!lip.open(QIODevice::ReadOnly))
    {
        QMessageBox::warning(this, QStringLiteral("Package .fuz"),
            QStringLiteral("Could not read lip animation:\n%1").arg(lipPath));
        return;
    }
    const QByteArray lipData = lip.readAll();
    lip.close();

    const QString fuzPath = wavInfo.absolutePath()
        + QStringLiteral("/%1.fuz").arg(wavInfo.completeBaseName());
    if (!FuzWriter::writeFile(fuzPath, lipData, audio))
    {
        QMessageBox::critical(this, QStringLiteral("Package .fuz"),
            QStringLiteral("Could not write:\n%1").arg(fuzPath));
        return;
    }

    // Read the archive back through the parser before declaring success, so
    // the packaged file is known-good rather than merely written.
    FuzParser verify;
    if (!FuzParser::loadFile(fuzPath, verify) || verify.audioData != audio
        || verify.lipData != lipData)
    {
        QMessageBox::warning(this, QStringLiteral("Package .fuz"),
            QStringLiteral("The written archive failed verification:\n%1")
                .arg(fuzPath));
        return;
    }

    QMessageBox::information(this, QStringLiteral("Package .fuz"),
        QStringLiteral("Voice archive written to:\n%1").arg(fuzPath));
    LOG_INFO(QString("InfoDataWidget: packaged .fuz %1").arg(fuzPath));
}

void InfoDataWidget::onCompileFragment()
{
    if (!m_fragmentEdit) return;
    QString fragment = m_fragmentEdit->toPlainText().trimmed();
    if (fragment.isEmpty())
    {
        QMessageBox::information(this, QStringLiteral("Compile Fragment"),
            QStringLiteral("Fragment is empty."));
        return;
    }

    // Write fragment to a temp .psc so the PapyrusCompiler pipeline can pick it up.
    QString tempDir = QDir::tempPath() + QStringLiteral("/openck_fragment");
    QDir().mkpath(tempDir);
    QString scriptPath = tempDir + QStringLiteral("/fragment.psc");
    QFile scriptFile(scriptPath);
    if (!scriptFile.open(QIODevice::WriteOnly | QIODevice::Truncate))
    {
        QMessageBox::critical(this, QStringLiteral("Compile Fragment"),
            QStringLiteral("Could not write temp script:\n%1").arg(scriptPath));
        return;
    }
    QTextStream ts(&scriptFile);
    ts << fragment;
    scriptFile.close();

    PapyrusCompiler compiler;
    QString compilerPath = PapyrusCompiler::detectCompilerPath();
    if (!compilerPath.isEmpty())
        compiler.setCompilerPath(compilerPath);
    compiler.setScriptPath(scriptPath);
    compiler.setOutputPath(tempDir);

    LOG_INFO(QString("Compiling dialogue fragment: %1").arg(scriptPath));

    bool ok = compiler.compile();
    if (ok)
    {
        QMessageBox::information(this, QStringLiteral("Compile Fragment"),
            QStringLiteral("Fragment compiled successfully."));
    }
    else
    {
        QString detail;
        for (const auto& e : compiler.getLastErrors())
            detail += QString("[%1] %2:%3: %4\n")
                .arg(e.severity == CompilerError::Severity::Fatal ? QStringLiteral("fatal")
                     : e.severity == CompilerError::Severity::Error ? QStringLiteral("error")
                     : QStringLiteral("warning"))
                .arg(e.file)
                .arg(e.line)
                .arg(e.message);
        if (detail.isEmpty()) detail = QStringLiteral("Compilation failed (no detail).");
        QMessageBox::warning(this, QStringLiteral("Compile Fragment"), detail);
    }
}

} // namespace openck