// Copyright 2026 sACNView fork contributors
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
// http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include "scenariowindow.h"
#include "ui_scenariowindow.h"

#include "sacnsender.h"
#include "testsuite.h"
#include "transmitwindow.h"
#include "universeview.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QApplication>
#include <QHeaderView>
#include <QMdiArea>
#include <QMdiSubWindow>
#include <QMessageBox>
#include <QSaveFile>
#include <QTextStream>

#include <algorithm>

namespace
{
    enum Columns
    {
        COL_STEP,
        COL_TIME,
        COL_ACTION,
        COL_RESULT,
        COL_DELAY,
        COL_DETAIL,
        COL_COUNT
    };
}

ScenarioWindow::ScenarioWindow(QWidget * parent) : QWidget(parent), ui(new Ui::ScenarioWindow)
{
    ui->setupUi(this);
    ui->twSteps->setColumnCount(COL_COUNT);
    ui->twSteps->setHorizontalHeaderLabels({tr("Step"), tr("t (ms)"), tr("Action"), tr("Result"), tr("Delay (ms)"), tr("Detail")});
    ui->twSteps->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    ui->twSteps->horizontalHeader()->setStretchLastSection(true);

    // The transmit engine is created in the GUI thread, as by the Transmit windows
    CStreamServer::getInstance();

    m_thread.setObjectName(QStringLiteral("Scenario runner"));
    m_thread.start(QThread::TimeCriticalPriority);
    updateControls();
}

ScenarioWindow::~ScenarioWindow()
{
    releaseRunner();
    m_thread.quit();
    m_thread.wait();
    delete ui;
}

void ScenarioWindow::releaseRunner()
{
    if (!m_runner) return;
    ScenarioRunner * runner = m_runner;
    m_runner = nullptr;
    // Stopped and deleted in its own thread (its senders and timers live there)
    QMetaObject::invokeMethod(runner, [runner]() { delete runner; }, Qt::BlockingQueuedConnection);
    UniverseView::refreshMergeControls();
}

void ScenarioWindow::log(const QString & text)
{
    ui->teLog->appendPlainText(QStringLiteral("%1  %2").arg(QTime::currentTime().toString(QStringLiteral("HH:mm:ss.zzz")), text));
}

void ScenarioWindow::updateControls()
{
    const bool running = m_runner && m_runner->isRunning();
    ui->btnLoad->setEnabled(!running);
    ui->btnReload->setEnabled(!running && !m_fileName.isEmpty());
    ui->btnFromTransmit->setEnabled(!running);
    ui->btnStart->setEnabled(!running && m_loaded && !m_scenario.steps.empty());
    ui->btnStop->setEnabled(running);
    ui->sbRuns->setEnabled(!running);
    ui->cbMerge->setEnabled(!running);
    ui->btnSaveReport->setEnabled(!running && !m_lastReport.isEmpty());
}

void ScenarioWindow::on_btnLoad_clicked()
{
    const QString fileName = QFileDialog::getOpenFileName(
        this,
        tr("Load Scenario"),
        m_fileName.isEmpty() ? TestSuite::lastFolder() : QFileInfo(m_fileName).absolutePath(),
        tr("Scenario (*.json);;All files (*)"));
    if (fileName.isEmpty()) return;
    TestSuite::setLastFolder(fileName);
    loadFile(fileName);
}


void ScenarioWindow::on_btnFromTransmit_clicked()
{
    // The Transmit windows open in the same MDI area, in creation order
    QMdiArea * area = nullptr;
    for (QWidget * w = parentWidget(); w && !area; w = w->parentWidget()) area = qobject_cast<QMdiArea *>(w);
    QList<const transmitwindow *> windows;
    if (area)
    {
        for (QMdiSubWindow * sub : area->subWindowList(QMdiArea::CreationOrder))
            if (const auto * tx = qobject_cast<const transmitwindow *>(sub->widget())) windows << tx;
    }
    else // floating windows (Preferences, window mode)
    {
        for (QWidget * w : QApplication::allWidgets())
            if (const auto * tx = qobject_cast<const transmitwindow *>(w)) windows << tx;
    }
    if (windows.isEmpty())
    {
        QMessageBox::information(this, tr("From Transmit"), tr("No Transmit window is open."));
        return;
    }

    // Sources T1, T2, ... started at t = 0 with their levels, stopped after kHoldMs
    constexpr qint64 kHoldMs = 10000;
    std::vector<ScenarioSource> sources;
    std::vector<std::array<quint8, MAX_DMX_ADDRESS>> levels;
    QStringList notes;
    for (const auto * tx : std::as_const(windows))
    {
        sources.push_back(tx->scenarioSource(QStringLiteral("T%1").arg(sources.size() + 1), notes));
        levels.push_back(tx->levels());
    }
    Scenario scenario = Scenario::fromConfiguration(sources, levels, kHoldMs);
    scenario.name = tr("Transmit windows");
    scenario.description = tr("Saved from %n Transmit window(s) on %1: start at 0 ms, stop at %2 ms.", nullptr, static_cast<int>(windows.size()))
                               .arg(QDateTime::currentDateTime().toString(Qt::ISODate))
                               .arg(kHoldMs);
    scenario.merge = Preferences::Instance().GetRxMergeMode();
    scenario.applySync = Preferences::Instance().GetRxApplySync();

    const QString fileName = QFileDialog::getSaveFileName(
        this,
        tr("Save Transmit windows as Scenario"),
        QDir(m_fileName.isEmpty() ? TestSuite::scenariosFolder() : QFileInfo(m_fileName).absolutePath()).filePath(QStringLiteral("transmit-windows.json")),
        tr("Scenario (*.json);;All files (*)"));
    if (fileName.isEmpty()) return;

    QString error;
    if (!scenario.save(fileName, error))
    {
        QMessageBox::warning(this, tr("From Transmit"), tr("Cannot save %1:\n%2").arg(QFileInfo(fileName).fileName(), error));
        return;
    }
    log(tr("Saved %1 Transmit window(s) as %2").arg(windows.size()).arg(QDir::toNativeSeparators(fileName)));
    for (const auto & note : std::as_const(notes)) log(tr("Note: %1").arg(note));
    log(tr("Stop the Transmit windows before running it: otherwise they also send on the same universes."));
    if (loadFile(fileName) && !notes.isEmpty())
        QMessageBox::information(this, tr("From Transmit"), tr("Saved, with some notes:\n\n%1").arg(notes.join(QLatin1Char('\n'))));
}
void ScenarioWindow::on_btnReload_clicked()
{
    if (!m_fileName.isEmpty()) loadFile(m_fileName);
}

bool ScenarioWindow::loadFile(const QString & fileName)
{
    Scenario scenario;
    QString error;
    if (!Scenario::load(fileName, scenario, error))
    {
        log(tr("Cannot load %1: %2").arg(QFileInfo(fileName).fileName(), error));
        QMessageBox::warning(this, tr("Load Scenario"), tr("Cannot load %1:\n%2").arg(QFileInfo(fileName).fileName(), error));
        return false;
    }

    m_fileName = fileName;
    m_scenario = scenario;
    m_loaded = true;
    m_lastReport.clear();
    ui->lblFile->setText(QFileInfo(fileName).fileName());
    ui->lblFile->setToolTip(QDir::toNativeSeparators(fileName));
    setWindowTitle(tr("Scenario - %1").arg(m_scenario.name.isEmpty() ? QFileInfo(fileName).fileName() : m_scenario.name));

    QStringList sources;
    for (const auto & s : m_scenario.sources) sources << QStringLiteral("%1 (U%2, P%3)").arg(s.id).arg(s.universe).arg(s.priority);
    QString summary = m_scenario.name.isEmpty() ? QString() : QStringLiteral("<b>%1</b><br>").arg(m_scenario.name.toHtmlEscaped());
    if (!m_scenario.description.isEmpty()) summary += m_scenario.description.toHtmlEscaped() + QStringLiteral("<br>");
    summary += tr("Sources: %1. Reference receiver: %2, sync %3. Duration %4 ms, preroll %5 ms.")
                   .arg(sources.join(QStringLiteral(", ")).toHtmlEscaped())
                   .arg(m_scenario.merge == Preferences::RxMergeMode::LTP ? QStringLiteral("LTP") : QStringLiteral("HTP"))
                   .arg(m_scenario.applySync ? tr("applied") : tr("not applied"))
                   .arg(m_scenario.duration())
                   .arg(m_scenario.prerollMs);
    ui->lblSummary->setText(summary);
    fillSteps();
    log(tr("Loaded %1: %2 sources, %3 steps").arg(QFileInfo(fileName).fileName()).arg(m_scenario.sources.size()).arg(m_scenario.steps.size()));
    ui->lblStatus->clear();
    updateControls();
    return true;
}

void ScenarioWindow::fillSteps()
{
    ui->twSteps->setRowCount(static_cast<int>(m_scenario.steps.size()));
    for (int row = 0; row < static_cast<int>(m_scenario.steps.size()); ++row)
    {
        const ScenarioStep & step = m_scenario.steps[static_cast<size_t>(row)];
        auto set = [&](int col, const QString & text) {
            auto * item = new QTableWidgetItem(text);
            ui->twSteps->setItem(row, col, item);
        };
        set(COL_STEP, QString::number(step.line));
        set(COL_TIME, QString::number(step.t));
        set(COL_ACTION, step.describe());
        set(COL_RESULT, QString());
        set(COL_DELAY, QString());
        set(COL_DETAIL, QString());
    }
}

void ScenarioWindow::on_btnStart_clicked()
{
    if (!m_loaded || (m_runner && m_runner->isRunning())) return;
    releaseRunner();

    auto * runner = new ScenarioRunner(m_scenario, new ListenerReceiver());
    runner->setRepeat(ui->sbRuns->value());
    if (ui->cbMerge->currentIndex() > 0)
        runner->setMergeOverride(static_cast<int>(
            ui->cbMerge->currentIndex() == 1 ? Preferences::RxMergeMode::HTP : Preferences::RxMergeMode::LTP));
    runner->moveToThread(&m_thread);
    connect(runner, &ScenarioRunner::runStarted, this, &ScenarioWindow::onRunStarted);
    connect(runner, &ScenarioRunner::stepExecuted, this, &ScenarioWindow::onStepExecuted);
    connect(runner, &ScenarioRunner::runFinished, this, &ScenarioWindow::onRunFinished);
    connect(runner, &ScenarioRunner::finished, this, &ScenarioWindow::onFinished);
    connect(runner, &ScenarioRunner::message, this, &ScenarioWindow::onMessage);
    connect(runner, &ScenarioRunner::checkRequested, this, &ScenarioWindow::onCheckRequested);
    connect(runner, &ScenarioRunner::noteShown, this, [this](int, int, const QString & text) { log(tr("Note: %1").arg(text)); });
    runner->setManualChecks(true);
    m_runner = runner;
    m_failedExpects = 0;
    m_lastReport.clear();

    log(tr("Start: %1 run(s)").arg(ui->sbRuns->value()));
    QMetaObject::invokeMethod(runner, "start", Qt::BlockingQueuedConnection);
    UniverseView::refreshMergeControls(); // the settings of the scenario, not editable while it runs
    updateControls();
}

void ScenarioWindow::on_btnStop_clicked()
{
    if (m_runner) QMetaObject::invokeMethod(m_runner, "stop", Qt::QueuedConnection);
}

void ScenarioWindow::on_btnSaveReport_clicked()
{
    if (m_lastReport.isEmpty()) return;
    const QString base = m_fileName.isEmpty() ? QStringLiteral("scenario") : QFileInfo(m_fileName).completeBaseName();
    const QString fileName = QFileDialog::getSaveFileName(
        this,
        tr("Save Report"),
        QStringLiteral("%1-%2.csv").arg(base, QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"))),
        tr("CSV (*.csv)"));
    if (fileName.isEmpty()) return;
    QSaveFile file(fileName);
    if (!file.open(QIODevice::WriteOnly) || file.write(m_lastReport.toUtf8()) < 0 || !file.commit())
        QMessageBox::warning(this, tr("Save Report"), tr("Cannot save %1:\n%2").arg(fileName, file.errorString()));
    else
        log(tr("Report saved: %1").arg(QDir::toNativeSeparators(fileName)));
}

void ScenarioWindow::onRunStarted(int run)
{
    fillSteps();
    ui->lblStatus->setText(tr("Run %1 of %2").arg(run).arg(ui->sbRuns->value()));
}

void ScenarioWindow::onStepExecuted(const ScenarioStepResult & result)
{
    const int row = result.index;
    if (row < 0 || row >= ui->twSteps->rowCount()) return;
    ui->twSteps->item(row, COL_DELAY)->setText(QString::number(result.actual - result.planned));
    if (result.expect)
    {
        auto * item = ui->twSteps->item(row, COL_RESULT);
        item->setText(result.skipped ? tr("skipped") : result.passed ? tr("passed") : tr("FAILED"));
        item->setBackground(result.skipped ? QColor(0xee, 0xee, 0xee) : result.passed ? QColor(0xe5, 0xf4, 0xe4) : QColor(0xfb, 0xeb, 0xeb));
        item->setForeground(Qt::black);
        ui->twSteps->item(row, COL_DETAIL)->setText(result.detail);
        if (!result.passed)
        {
            ++m_failedExpects;
            const ScenarioStep & step = m_scenario.steps[static_cast<size_t>(row)];
            log(tr("Run %1, step %2 at %3 ms FAILED: %4 - %5").arg(result.run).arg(step.line).arg(result.actual).arg(step.describe(), result.detail));
        }
    }
    else
    {
        ui->twSteps->item(row, COL_RESULT)->setText(tr("done"));
    }
    ui->twSteps->scrollToItem(ui->twSteps->item(row, COL_STEP));
}

void ScenarioWindow::onRunFinished(int run, bool passed)
{
    log(tr("Run %1: %2").arg(run).arg(passed ? tr("passed") : tr("FAILED")));
}

void ScenarioWindow::onFinished(bool allPassed, bool aborted)
{
    UniverseView::refreshMergeControls(); // the reception settings are the user's again
    if (m_runner)
    {
        m_lastReport = m_runner->resultsCsv();
        const int done = m_runner->runsDone();
        const int passed = m_runner->runsPassed();

        // Delay statistics of the executed steps
        qint64 maxDelay = 0;
        double sum = 0;
        const auto & results = m_runner->results();
        for (const auto & r : results)
        {
            maxDelay = std::max(maxDelay, r.actual - r.planned);
            sum += static_cast<double>(r.actual - r.planned);
        }
        const QString delays = results.empty()
            ? QString()
            : tr(" Step delay: mean %1 ms, max %2 ms.").arg(sum / static_cast<double>(results.size()), 0, 'f', 1).arg(maxDelay);

        const QString text = aborted ? tr("Stopped after %1 run(s), %2 passed.").arg(done).arg(passed)
            : allPassed             ? tr("PASSED: %1 of %1 run(s).").arg(done)
                                    : tr("FAILED: %1 of %2 run(s) passed, %3 failed expectation(s).").arg(passed).arg(done).arg(m_failedExpects);
        ui->lblStatus->setText(text + delays);
        log(text + delays);
    }
    updateControls();
}

void ScenarioWindow::onMessage(const QString & text)
{
    log(text);
}

void ScenarioWindow::onCheckRequested(int run, int index, const QString & question)
{
    // Check on the device under test: the run waits (the Receiver Test window has a full panel)
    log(tr("Run %1, check: %2").arg(run).arg(question));
    QMessageBox box(QMessageBox::Question, tr("Check on the device"), question, QMessageBox::NoButton, this);
    QPushButton * pass = box.addButton(tr("Passed"), QMessageBox::YesRole);
    QPushButton * fail = box.addButton(tr("Failed"), QMessageBox::NoRole);
    box.addButton(tr("Skip"), QMessageBox::RejectRole);
    box.setDefaultButton(pass);
    box.exec();
    const int verdict = box.clickedButton() == pass ? ScenarioRunner::Passed : box.clickedButton() == fail ? ScenarioRunner::Failed : ScenarioRunner::Skipped;
    Q_UNUSED(index);
    if (m_runner) QMetaObject::invokeMethod(m_runner, "answerCheck", Qt::QueuedConnection, Q_ARG(int, verdict), Q_ARG(QString, QString()));
}
