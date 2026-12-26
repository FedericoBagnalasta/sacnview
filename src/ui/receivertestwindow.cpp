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
#include "receivertestwindow.h"

#include "sacnsender.h"
#include "universeview.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSaveFile>
#include <QSettings>
#include <QSpinBox>
#include <QSplitter>
#include <QTextStream>
#include <QTime>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace
{
    enum Columns
    {
        COL_TEST,
        COL_NEEDS,
        COL_RESULT,
        COL_COUNT
    };

    constexpr int kTestRole = Qt::UserRole; // index in m_tests (-1: category)
    constexpr int kWasCheckedRole = Qt::UserRole + 1; // check state before the test became not applicable

    const QStringList kFunctionOrder = {QStringLiteral("htp"), QStringLiteral("ltp"), QStringLiteral("pap"), QStringLiteral("sync")};

    // Merge mode the device must be set to for the test (empty: any)
    QString mergeOf(const Scenario & s)
    {
        if (s.requirements.contains(QStringLiteral("ltp"))) return QStringLiteral("ltp");
        if (s.requirements.contains(QStringLiteral("htp"))) return QStringLiteral("htp");
        return {};
    }

    QString markdownCell(QString text)
    {
        return text.replace(QLatin1Char('|'), QStringLiteral("\\|")).replace(QLatin1Char('\n'), QLatin1Char(' '));
    }
} // namespace

ReceiverTestWindow::ReceiverTestWindow(QWidget * parent) : QWidget(parent)
{
    setWindowTitle(tr("Receiver Test"));

    // Device under test
    auto * gbDevice = new QGroupBox(tr("Device under test"), this);
    auto * deviceForm = new QFormLayout(gbDevice);
    m_rbMulticast = new QRadioButton(tr("Multicast"), gbDevice);
    m_rbUnicast = new QRadioButton(tr("Unicast to"), gbDevice);
    m_leAddress = new QLineEdit(gbDevice);
    m_leAddress->setPlaceholderText(QStringLiteral("192.168.1.50"));
    m_rbMulticast->setChecked(true);
    auto * destRow = new QHBoxLayout();
    destRow->addWidget(m_rbMulticast);
    destRow->addWidget(m_rbUnicast);
    destRow->addWidget(m_leAddress, 1);
    deviceForm->addRow(tr("Destination"), destRow);
    m_sbBase = new QSpinBox(gbDevice);
    m_sbBase->setRange(1, 63900);
    m_sbBase->setToolTip(tr("Universe the device listens to: universe 1 of the tests becomes this universe, "
                            "universe 2 the next one, and so on (sync addresses too)"));
    deviceForm->addRow(tr("First universe"), m_sbBase);

    auto * functionsRow = new QHBoxLayout();
    for (const QString & f : kFunctionOrder)
    {
        auto * cb = new QCheckBox(TestSuite::functionName(f), gbDevice);
        cb->setChecked(true);
        m_functions.insert(f, cb);
        functionsRow->addWidget(cb);
        connect(cb, &QCheckBox::toggled, this, &ReceiverTestWindow::updateCompatibility);
    }
    m_functions.value(QStringLiteral("htp"))->setToolTip(tr("The device can merge sources of equal priority with HTP"));
    m_functions.value(QStringLiteral("ltp"))->setToolTip(tr("The device can merge sources of equal priority with LTP"));
    m_functions.value(QStringLiteral("pap"))->setToolTip(tr("The device uses the per-address priorities (start code 0xDD)"));
    m_functions.value(QStringLiteral("sync"))->setToolTip(tr("The device supports E1.31 Universe Synchronization"));
    functionsRow->addStretch();
    deviceForm->addRow(tr("Modes and functions"), functionsRow);

    m_cbVerification = new QComboBox(gbDevice);
    m_cbVerification->addItem(tr("Checks on the device + sACNView receiver"), DeviceAndReference);
    m_cbVerification->addItem(tr("Checks on the device only"), DeviceOnly);
    m_cbVerification->addItem(tr("sACNView receiver only (automatic, multicast)"), ReferenceOnly);
    m_cbVerification->setToolTip(tr("Checks on the device: at each check the test waits for your answer. "
                                    "sACNView receiver: the expected results are also verified by sACNView's own receiver "
                                    "(only with multicast: it does not see the unicast traffic)."));
    deviceForm->addRow(tr("Verification"), m_cbVerification);

    // Tests
    auto * gbTests = new QGroupBox(tr("Tests"), this);
    auto * testsLayout = new QVBoxLayout(gbTests);
    m_tree = new QTreeWidget(gbTests);
    m_tree->setColumnCount(COL_COUNT);
    m_tree->setHeaderLabels({tr("Test"), tr("Needs"), tr("Result")});
    m_tree->header()->setStretchLastSection(false);
    m_tree->header()->setSectionResizeMode(COL_TEST, QHeaderView::Stretch);
    m_tree->header()->setSectionResizeMode(COL_NEEDS, QHeaderView::ResizeToContents);
    m_tree->header()->setSectionResizeMode(COL_RESULT, QHeaderView::ResizeToContents);
    testsLayout->addWidget(m_tree, 1);
    m_lblDescription = new QLabel(gbTests);
    m_lblDescription->setWordWrap(true);
    m_lblDescription->setMinimumHeight(40);
    m_lblDescription->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    testsLayout->addWidget(m_lblDescription);
    auto * treeButtons = new QHBoxLayout();
    m_btnAll = new QPushButton(tr("Select all"), gbTests);
    m_btnNone = new QPushButton(tr("Select none"), gbTests);
    m_btnAddFolder = new QPushButton(tr("Add folder..."), gbTests);
    m_btnAddFolder->setToolTip(tr("Add the scenarios (*.json) of a folder; their \"category\" and \"requires\" keys place them in the list"));
    treeButtons->addWidget(m_btnAll);
    treeButtons->addWidget(m_btnNone);
    treeButtons->addStretch();
    treeButtons->addWidget(m_btnAddFolder);
    testsLayout->addLayout(treeButtons);

    // Check panel
    m_gbCheck = new QGroupBox(tr("Check on the device"), this);
    auto * checkLayout = new QVBoxLayout(m_gbCheck);
    m_lblNote = new QLabel(m_gbCheck);
    m_lblNote->setWordWrap(true);
    m_lblNote->setStyleSheet(QStringLiteral("color: #2a6fb0;"));
    checkLayout->addWidget(m_lblNote);
    m_lblQuestion = new QLabel(m_gbCheck);
    m_lblQuestion->setWordWrap(true);
    QFont big = m_lblQuestion->font();
    big.setPointSizeF(big.pointSizeF() * 1.25);
    big.setBold(true);
    m_lblQuestion->setFont(big);
    m_lblQuestion->setMinimumHeight(50);
    checkLayout->addWidget(m_lblQuestion);
    m_leNote = new QLineEdit(m_gbCheck);
    m_leNote->setPlaceholderText(tr("Note for the report (optional)"));
    checkLayout->addWidget(m_leNote);
    auto * answerRow = new QHBoxLayout();
    m_btnPass = new QPushButton(m_gbCheck);
    m_btnFail = new QPushButton(m_gbCheck);
    m_btnSkip = new QPushButton(m_gbCheck);
    answerRow->addWidget(m_btnPass);
    answerRow->addWidget(m_btnFail);
    answerRow->addWidget(m_btnSkip);
    answerRow->addStretch();
    checkLayout->addLayout(answerRow);

    // Execution
    auto * runRow = new QHBoxLayout();
    m_btnStart = new QPushButton(tr("Start"), this);
    m_btnStop = new QPushButton(tr("Stop"), this);
    m_btnReport = new QPushButton(tr("Save report..."), this);
    m_lblStatus = new QLabel(this);
    m_lblStatus->setWordWrap(true);
    runRow->addWidget(m_btnStart);
    runRow->addWidget(m_btnStop);
    runRow->addWidget(m_lblStatus, 1);
    runRow->addWidget(m_btnReport);
    m_log = new QPlainTextEdit(this);
    m_log->setReadOnly(true);
    m_log->setMaximumBlockCount(5000);

    auto * left = new QWidget(this);
    auto * leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->addWidget(gbDevice);
    leftLayout->addWidget(gbTests, 1);
    auto * right = new QWidget(this);
    auto * rightLayout = new QVBoxLayout(right);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->addWidget(m_gbCheck);
    rightLayout->addLayout(runRow);
    rightLayout->addWidget(m_log, 1);
    auto * splitter = new QSplitter(Qt::Horizontal, this);
    splitter->addWidget(left);
    splitter->addWidget(right);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 1);
    auto * mainLayout = new QVBoxLayout(this);
    mainLayout->addWidget(splitter);

    connect(m_btnAll, &QPushButton::clicked, this, [this]() { selectAll(true); });
    connect(m_btnNone, &QPushButton::clicked, this, [this]() { selectAll(false); });
    connect(m_btnAddFolder, &QPushButton::clicked, this, &ReceiverTestWindow::addFolder);
    connect(m_btnStart, &QPushButton::clicked, this, &ReceiverTestWindow::start);
    connect(m_btnStop, &QPushButton::clicked, this, &ReceiverTestWindow::stop);
    connect(m_btnReport, &QPushButton::clicked, this, &ReceiverTestWindow::saveReport);
    connect(m_btnPass, &QPushButton::clicked, this, [this]() { answer(ScenarioRunner::Passed); });
    connect(m_btnFail, &QPushButton::clicked, this, [this]() { answer(ScenarioRunner::Failed); });
    connect(m_btnSkip, &QPushButton::clicked, this, [this]() { answer(ScenarioRunner::Skipped); });
    connect(m_tree, &QTreeWidget::currentItemChanged, this, &ReceiverTestWindow::showDescription);
    connect(m_rbUnicast, &QRadioButton::toggled, this, &ReceiverTestWindow::updateControls);

    // Built-in library
    QStringList errors;
    addTests(TestSuite::load(TestSuite::kBuiltIn, tr("Other"), errors));
    for (const auto & e : std::as_const(errors)) log(tr("Built-in test not loaded: %1").arg(e));
    loadSettings();
    updateCompatibility();

    // The transmit engine is created in the GUI thread, as by the Transmit windows
    CStreamServer::getInstance();
    m_thread.setObjectName(QStringLiteral("Receiver test runner"));
    m_thread.start(QThread::TimeCriticalPriority);
    m_nextTimer.setSingleShot(true);
    connect(&m_nextTimer, &QTimer::timeout, this, &ReceiverTestWindow::startNext);

    hidePanel();
    updateControls();
    log(tr("%1 tests loaded. Set the device under test, choose the tests, then Start.").arg(m_tests.size()));
}

ReceiverTestWindow::~ReceiverTestWindow()
{
    saveSettings();
    releaseRunner();
    m_thread.quit();
    m_thread.wait();
}

void ReceiverTestWindow::releaseRunner()
{
    if (!m_runner) return;
    ScenarioRunner * runner = m_runner;
    m_runner = nullptr;
    // Stopped and deleted in its own thread (its senders and timers live there)
    QMetaObject::invokeMethod(runner, [runner]() { delete runner; }, Qt::BlockingQueuedConnection);
    UniverseView::refreshMergeControls(); // the reception settings are the user's again
}

void ReceiverTestWindow::log(const QString & text)
{
    m_log->appendPlainText(QStringLiteral("%1  %2").arg(QTime::currentTime().toString(QStringLiteral("HH:mm:ss.zzz")), text));
}

void ReceiverTestWindow::loadSettings()
{
    QSettings settings;
    settings.beginGroup(QStringLiteral("ReceiverTest"));
    m_rbUnicast->setChecked(settings.value(QStringLiteral("unicast"), false).toBool());
    m_rbMulticast->setChecked(!m_rbUnicast->isChecked());
    m_leAddress->setText(settings.value(QStringLiteral("address")).toString());
    m_sbBase->setValue(settings.value(QStringLiteral("base"), 1).toInt());
    const QStringList functions = settings.value(QStringLiteral("functions"), kFunctionOrder).toStringList();
    for (auto it = m_functions.begin(); it != m_functions.end(); ++it)
    {
        const QSignalBlocker block(it.value());
        it.value()->setChecked(functions.contains(it.key()));
    }
    m_cbVerification->setCurrentIndex(qBound(0, settings.value(QStringLiteral("verification"), 0).toInt(), m_cbVerification->count() - 1));
    const QStringList unchecked = settings.value(QStringLiteral("unchecked")).toStringList();
    for (size_t i = 0; i < m_items.size(); ++i)
        if (unchecked.contains(QFileInfo(m_tests[i].file).fileName())) m_items[i]->setCheckState(COL_TEST, Qt::Unchecked);
}

void ReceiverTestWindow::saveSettings() const
{
    QSettings settings;
    settings.beginGroup(QStringLiteral("ReceiverTest"));
    settings.setValue(QStringLiteral("unicast"), m_rbUnicast->isChecked());
    settings.setValue(QStringLiteral("address"), m_leAddress->text());
    settings.setValue(QStringLiteral("base"), m_sbBase->value());
    settings.setValue(QStringLiteral("functions"), deviceFunctions());
    settings.setValue(QStringLiteral("verification"), m_cbVerification->currentIndex());
    QStringList unchecked;
    for (size_t i = 0; i < m_items.size(); ++i)
    {
        const bool enabled = m_items[i]->flags() & Qt::ItemIsEnabled;
        const bool checked = enabled ? m_items[i]->checkState(COL_TEST) == Qt::Checked : m_items[i]->data(COL_TEST, kWasCheckedRole).toBool();
        if (!checked) unchecked << QFileInfo(m_tests[i].file).fileName();
    }
    settings.setValue(QStringLiteral("unchecked"), unchecked);
}

void ReceiverTestWindow::addTests(const std::vector<SuiteTest> & tests)
{
    for (const auto & test : tests)
    {
        // Category item, created on first use (categories in order of appearance)
        QTreeWidgetItem * category = nullptr;
        for (int i = 0; i < m_tree->topLevelItemCount() && !category; ++i)
            if (m_tree->topLevelItem(i)->text(COL_TEST) == test.scenario.category) category = m_tree->topLevelItem(i);
        if (!category)
        {
            category = new QTreeWidgetItem(m_tree);
            category->setText(COL_TEST, test.scenario.category);
            category->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable | Qt::ItemIsAutoTristate | Qt::ItemIsSelectable);
            category->setData(COL_TEST, kTestRole, -1);
            QFont f = category->font(COL_TEST);
            f.setBold(true);
            category->setFont(COL_TEST, f);
        }
        const int index = static_cast<int>(m_tests.size());
        m_tests.push_back(test);
        auto * item = new QTreeWidgetItem(category);
        item->setText(COL_TEST, test.scenario.name);
        QStringList needs;
        for (const auto & f : test.scenario.requirements) needs << TestSuite::functionName(f);
        item->setText(COL_NEEDS, needs.join(QStringLiteral(", ")));
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable | Qt::ItemIsSelectable);
        item->setCheckState(COL_TEST, Qt::Checked);
        item->setData(COL_TEST, kTestRole, index);
        item->setData(COL_TEST, kWasCheckedRole, true);
        item->setToolTip(COL_TEST, QDir::toNativeSeparators(test.file));
        m_items.push_back(item);
        category->setExpanded(true);
    }
}

void ReceiverTestWindow::addFolder()
{
    const QString dir = QFileDialog::getExistingDirectory(this, tr("Add the scenarios of a folder"), TestSuite::scenariosFolder());
    if (dir.isEmpty()) return;
    QStringList errors;
    const auto tests = TestSuite::load(dir, QFileInfo(dir).fileName(), errors);
    addTests(tests);
    for (const auto & e : std::as_const(errors)) log(tr("Not loaded: %1").arg(e));
    log(tr("%1 test(s) added from %2").arg(tests.size()).arg(QDir::toNativeSeparators(dir)));
    updateCompatibility();
}

QStringList ReceiverTestWindow::deviceFunctions() const
{
    QStringList list;
    for (const QString & f : kFunctionOrder)
        if (m_functions.value(f)->isChecked()) list << f;
    return list;
}

QHostAddress ReceiverTestWindow::destination() const
{
    return m_rbUnicast->isChecked() ? QHostAddress(m_leAddress->text().trimmed()) : QHostAddress();
}

void ReceiverTestWindow::selectAll(bool on)
{
    for (auto * item : m_items)
        if (item->flags() & Qt::ItemIsEnabled) item->setCheckState(COL_TEST, on ? Qt::Checked : Qt::Unchecked);
}

void ReceiverTestWindow::updateCompatibility()
{
    // A test that needs a function the device does not have cannot be selected
    const QStringList functions = deviceFunctions();
    int applicable = 0;
    for (size_t i = 0; i < m_items.size(); ++i)
    {
        QTreeWidgetItem * item = m_items[i];
        const QStringList missing = TestSuite::missing(m_tests[i].scenario, functions);
        const bool enabled = missing.isEmpty();
        if (enabled) ++applicable;
        const bool wasEnabled = item->flags() & Qt::ItemIsEnabled;
        if (enabled == wasEnabled) continue;
        if (enabled)
        {
            item->setFlags(item->flags() | Qt::ItemIsEnabled);
            item->setCheckState(COL_TEST, item->data(COL_TEST, kWasCheckedRole).toBool() ? Qt::Checked : Qt::Unchecked);
            item->setToolTip(COL_NEEDS, QString());
        }
        else
        {
            item->setData(COL_TEST, kWasCheckedRole, item->checkState(COL_TEST) == Qt::Checked);
            item->setCheckState(COL_TEST, Qt::Unchecked);
            item->setFlags(item->flags() & ~Qt::ItemIsEnabled);
            QStringList names;
            for (const auto & f : missing) names << TestSuite::functionName(f);
            item->setToolTip(COL_NEEDS, tr("Not applicable: the device does not have %1").arg(names.join(QStringLiteral(", "))));
        }
    }
    if (!m_running) m_lblStatus->setText(tr("%1 of %2 tests applicable to the device").arg(applicable).arg(m_items.size()));
}

void ReceiverTestWindow::showDescription()
{
    QTreeWidgetItem * item = m_tree->currentItem();
    const int index = item ? item->data(COL_TEST, kTestRole).toInt() : -1;
    if (index < 0)
    {
        m_lblDescription->clear();
        return;
    }
    const Scenario & s = m_tests[static_cast<size_t>(index)].scenario;
    int checks = 0;
    int expects = 0;
    for (const auto & step : s.steps)
    {
        if (step.type == ScenarioStep::Type::Check) ++checks;
        if (step.isExpect()) ++expects;
    }
    m_lblDescription->setText(tr("%1\n%2 check(s) on the device, %3 on sACNView's receiver; about %4 s plus the time of the answers.")
                                  .arg(s.description)
                                  .arg(checks)
                                  .arg(expects)
                                  .arg((s.duration() + s.prerollMs + 999) / 1000));
}

void ReceiverTestWindow::updateControls()
{
    const bool idle = !m_running;
    m_rbMulticast->setEnabled(idle);
    m_rbUnicast->setEnabled(idle);
    m_leAddress->setEnabled(idle && m_rbUnicast->isChecked());
    m_sbBase->setEnabled(idle);
    for (auto * cb : std::as_const(m_functions)) cb->setEnabled(idle);
    m_cbVerification->setEnabled(idle);
    m_tree->setEnabled(idle);
    m_btnAll->setEnabled(idle);
    m_btnNone->setEnabled(idle);
    m_btnAddFolder->setEnabled(idle);
    m_btnStart->setEnabled(idle);
    m_btnStop->setEnabled(!idle);
    m_btnReport->setEnabled(idle && !m_records.empty());
}

void ReceiverTestWindow::showPanel(const QString & title, const QString & text, bool setup)
{
    m_gbCheck->setTitle(title);
    m_lblQuestion->setText(text);
    m_leNote->clear();
    m_leNote->setVisible(!setup);
    m_btnPass->setText(setup ? tr("Continue") : tr("Passed"));
    m_btnFail->setVisible(!setup);
    m_btnSkip->setText(setup ? tr("Skip this test") : tr("Skip"));
    for (auto * b : {m_btnPass, m_btnFail, m_btnSkip}) b->setEnabled(true);
    m_btnPass->setDefault(true);
    m_btnPass->setFocus();
    QApplication::alert(this);
}

void ReceiverTestWindow::hidePanel()
{
    m_gbCheck->setTitle(tr("Check on the device"));
    m_lblQuestion->setText(m_running ? tr("Running: the questions appear here.") : QString());
    m_leNote->clear();
    m_leNote->setVisible(true);
    m_btnPass->setText(tr("Passed"));
    m_btnFail->setText(tr("Failed"));
    m_btnFail->setVisible(true);
    m_btnSkip->setText(tr("Skip"));
    for (auto * b : {m_btnPass, m_btnFail, m_btnSkip}) b->setEnabled(false);
}

void ReceiverTestWindow::start()
{
    if (m_running) return;
    const int verification = m_cbVerification->currentData().toInt();
    const bool unicast = m_rbUnicast->isChecked();
    if (unicast)
    {
        const QHostAddress address = destination();
        if (address.isNull() || address.protocol() != QAbstractSocket::IPv4Protocol)
        {
            QMessageBox::warning(this, windowTitle(), tr("Enter the IPv4 address of the device under test."));
            return;
        }
        if (verification == ReferenceOnly)
        {
            QMessageBox::warning(this,
                                 windowTitle(),
                                 tr("sACNView's receiver does not see the unicast traffic sent to the device: "
                                    "choose multicast, or a verification with checks on the device."));
            return;
        }
    }

    m_queue.clear();
    for (size_t i = 0; i < m_items.size(); ++i)
        if ((m_items[i]->flags() & Qt::ItemIsEnabled) && m_items[i]->checkState(COL_TEST) == Qt::Checked)
            m_queue.push_back(static_cast<int>(i));
    if (m_queue.empty())
    {
        QMessageBox::information(this, windowTitle(), tr("No test selected."));
        return;
    }

    saveSettings();
    for (auto * item : m_items)
    {
        item->setText(COL_RESULT, QString());
        item->setToolTip(COL_RESULT, QString());
        item->setBackground(COL_RESULT, QBrush());
    }
    m_records.clear();
    m_pos = 0;
    m_stopRequested = false;
    m_running = true;
    m_startedAt = QDateTime::currentDateTime();

    // With only one of HTP and LTP the device is assumed set to it; with both, ask before the
    // first test that needs one of them, and again when the next test needs the other one
    const QStringList functions = deviceFunctions();
    const bool both = functions.contains(QStringLiteral("htp")) && functions.contains(QStringLiteral("ltp"));
    m_deviceMerge = both ? QString() : functions.contains(QStringLiteral("ltp")) ? QStringLiteral("ltp") : QStringLiteral("htp");

    QStringList functionNames;
    for (const auto & f : functions) functionNames << TestSuite::functionName(f);
    m_reportHeader = tr("- Destination: %1\n- First universe: %2 (universe 1 of the tests)\n- Device modes and functions: %3\n- Verification: %4\n")
                         .arg(unicast ? tr("unicast to %1").arg(destination().toString()) : tr("multicast"))
                         .arg(m_sbBase->value())
                         .arg(functionNames.isEmpty() ? tr("none") : functionNames.join(QStringLiteral(", ")))
                         .arg(m_cbVerification->currentText());
    if (unicast && verification == DeviceAndReference)
        m_reportHeader += tr("- Unicast: sACNView's receiver does not see the traffic, only the checks on the device count\n");
    log(tr("Start: %1 test(s)").arg(m_queue.size()));
    for (const auto & line : m_reportHeader.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) log(line.mid(2));
    updateControls();
    hidePanel();
    startNext();
}

void ReceiverTestWindow::stop()
{
    if (!m_running) return;
    m_stopRequested = true;
    log(tr("Stop requested"));
    if (m_runner)
    {
        m_pending = Pending::None;
        hidePanel();
        QMetaObject::invokeMethod(m_runner, "stop", Qt::QueuedConnection);
    }
    else
        finishAll(true);
}

void ReceiverTestWindow::startNext()
{
    if (!m_running) return;
    if (m_stopRequested)
    {
        finishAll(true);
        return;
    }
    if (m_pos >= m_queue.size())
    {
        finishAll(false);
        return;
    }
    const SuiteTest & test = m_tests[static_cast<size_t>(m_queue[m_pos])];
    m_lblStatus->setText(tr("Test %1 of %2: %3").arg(m_pos + 1).arg(m_queue.size()).arg(test.scenario.name));

    // The device must be set to the merge mode of the test
    const QString merge = mergeOf(test.scenario);
    if (!merge.isEmpty() && merge != m_deviceMerge)
    {
        m_pending = Pending::Setup;
        m_lblNote->clear();
        showPanel(tr("Device setup"),
                  tr("The next test (\"%1\") needs the device set to %2. Set it, then Continue.").arg(test.scenario.name, TestSuite::functionName(merge)),
                  true);
        return;
    }
    runCurrent();
}

void ReceiverTestWindow::runCurrent()
{
    const int index = m_queue[m_pos];
    const SuiteTest & test = m_tests[static_cast<size_t>(index)];
    QTreeWidgetItem * item = m_items[static_cast<size_t>(index)];

    Scenario scenario = test.scenario;
    QString error;
    if (!scenario.retarget(m_sbBase->value(), destination(), error))
    {
        Record r;
        r.test = index;
        r.note = tr("not run: %1").arg(error);
        record(r);
        advance();
        return;
    }
    m_current = scenario;

    const int verification = m_cbVerification->currentData().toInt();
    releaseRunner();
    auto * runner = new ScenarioRunner(scenario, new ListenerReceiver());
    runner->setManualChecks(verification != ReferenceOnly);
    runner->setReferenceEnabled(verification != DeviceOnly && !m_rbUnicast->isChecked());
    runner->moveToThread(&m_thread);
    connect(runner, &ScenarioRunner::stepExecuted, this, &ReceiverTestWindow::onStepExecuted);
    connect(runner, &ScenarioRunner::checkRequested, this, &ReceiverTestWindow::onCheckRequested);
    connect(runner, &ScenarioRunner::noteShown, this, &ReceiverTestWindow::onNoteShown);
    connect(runner, &ScenarioRunner::finished, this, &ReceiverTestWindow::onTestFinished);
    connect(runner, &ScenarioRunner::message, this, [this](const QString & text) { log(text); });
    m_runner = runner;

    item->setText(COL_RESULT, tr("running"));
    m_tree->scrollToItem(item);
    m_lblNote->clear();
    m_lblQuestion->setText(tr("Running \"%1\": the questions appear here.").arg(scenario.name));
    log(tr("Test %1 of %2: %3").arg(m_pos + 1).arg(m_queue.size()).arg(scenario.name));
    QMetaObject::invokeMethod(runner, "start", Qt::BlockingQueuedConnection);
    UniverseView::refreshMergeControls(); // the settings of the test, not editable while it runs
}

void ReceiverTestWindow::advance()
{
    ++m_pos;
    // A short pause: the receivers drop the sources of the previous test (Stream_Terminated)
    m_nextTimer.start(500);
}

void ReceiverTestWindow::answer(int verdict)
{
    if (m_pending == Pending::Setup)
    {
        m_pending = Pending::None;
        hidePanel();
        const SuiteTest & test = m_tests[static_cast<size_t>(m_queue[m_pos])];
        if (verdict == ScenarioRunner::Passed)
        {
            m_deviceMerge = mergeOf(test.scenario);
            log(tr("Device set to %1").arg(TestSuite::functionName(m_deviceMerge)));
            runCurrent();
        }
        else
        {
            Record r;
            r.test = m_queue[m_pos];
            r.note = tr("not run: skipped by the operator (device not set to %1)").arg(TestSuite::functionName(mergeOf(test.scenario)));
            record(r);
            advance();
        }
        return;
    }
    if (m_pending != Pending::Check || !m_runner) return;
    m_pending = Pending::None;
    const QString note = m_leNote->text();
    hidePanel();
    QMetaObject::invokeMethod(m_runner, "answerCheck", Qt::QueuedConnection, Q_ARG(int, verdict), Q_ARG(QString, note));
}

void ReceiverTestWindow::onStepExecuted(const ScenarioStepResult & result)
{
    if (!result.expect || result.index < 0 || static_cast<size_t>(result.index) >= m_current.steps.size()) return;
    const ScenarioStep & step = m_current.steps[static_cast<size_t>(result.index)];
    if (result.check)
    {
        if (m_cbVerification->currentData().toInt() != ReferenceOnly)
            log(tr("Check at %1 ms: %2 -> %3").arg(step.t).arg(m_current.text(step), result.detail));
    }
    else if (!result.skipped && !result.passed)
        log(tr("sACNView receiver, step %1 at %2 ms FAILED: %3 - %4").arg(step.line).arg(result.actual).arg(step.describe(), result.detail));
}

void ReceiverTestWindow::onCheckRequested(int, int, const QString & question)
{
    if (m_stopRequested) return;
    m_pending = Pending::Check;
    showPanel(tr("Check on the device - test %1 of %2").arg(m_pos + 1).arg(m_queue.size()), question, false);
}

void ReceiverTestWindow::onNoteShown(int, int, const QString & text)
{
    m_lblNote->setText(text);
    log(tr("Note: %1").arg(text));
}

void ReceiverTestWindow::onTestFinished(bool, bool aborted)
{
    if (!m_runner) return;
    Record r;
    r.test = m_queue[m_pos];
    r.run = true;
    r.scenario = m_current;
    r.results = m_runner->results();
    r.outcome = TestSuite::outcome(r.results, aborted);
    releaseRunner();
    m_pending = Pending::None;
    hidePanel();
    m_lblNote->clear();
    log(tr("Result: %1").arg(TestSuite::outcomeName(r.outcome)));
    record(r);
    if (aborted || m_stopRequested)
        finishAll(true);
    else
        advance();
}

void ReceiverTestWindow::record(Record r)
{
    QTreeWidgetItem * item = m_items[static_cast<size_t>(r.test)];
    if (!r.run)
    {
        item->setText(COL_RESULT, tr("not run"));
        item->setToolTip(COL_RESULT, r.note);
        log(tr("%1: %2").arg(m_tests[static_cast<size_t>(r.test)].scenario.name, r.note));
    }
    else
    {
        item->setText(COL_RESULT, TestSuite::outcomeName(r.outcome));
        QColor color(0xee, 0xee, 0xee);
        if (r.outcome == TestSuite::Outcome::Passed) color = QColor(0xe5, 0xf4, 0xe4);
        if (r.outcome == TestSuite::Outcome::Failed) color = QColor(0xfb, 0xeb, 0xeb);
        item->setBackground(COL_RESULT, color);
        item->setForeground(COL_RESULT, Qt::black);
    }
    m_records.push_back(std::move(r));
}

void ReceiverTestWindow::finishAll(bool stopped)
{
    m_finishedAt = QDateTime::currentDateTime();
    m_running = false;
    m_nextTimer.stop(); // stopped between two tests: not in the next execution
    m_pending = Pending::None;
    releaseRunner();
    hidePanel();
    m_lblNote->clear();

    int passed = 0;
    int failed = 0;
    int other = static_cast<int>(m_queue.size() - std::min(m_queue.size(), m_records.size())); // not reached
    for (const auto & r : m_records)
    {
        if (r.run && r.outcome == TestSuite::Outcome::Passed)
            ++passed;
        else if (r.run && r.outcome == TestSuite::Outcome::Failed)
            ++failed;
        else
            ++other;
    }
    const QString text = tr("%1: %2 passed, %3 failed, %4 not verified or not run.")
                             .arg(stopped ? tr("Stopped") : tr("Finished"))
                             .arg(passed)
                             .arg(failed)
                             .arg(other);
    m_lblStatus->setText(text);
    log(text);
    updateControls();
}

QString ReceiverTestWindow::report() const
{
    QString md;
    QTextStream out(&md);
    out << "# " << tr("Receiver test report") << "\n\n";
    out << tr("- Date: %1 - %2\n").arg(m_startedAt.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")), m_finishedAt.toString(QStringLiteral("HH:mm:ss")));
    out << m_reportHeader << "\n";

    // Summary
    out << "## " << tr("Summary") << "\n\n";
    out << "| # | " << tr("Category") << " | " << tr("Test") << " | " << tr("Result") << " |\n|---|---|---|---|\n";
    int n = 0;
    for (const auto & r : m_records)
    {
        const Scenario & s = m_tests[static_cast<size_t>(r.test)].scenario;
        out << "| " << ++n << " | " << markdownCell(s.category) << " | " << markdownCell(s.name) << " | "
            << (r.run ? TestSuite::outcomeName(r.outcome) : markdownCell(r.note)) << " |\n";
    }
    for (size_t i = m_records.size(); i < m_queue.size(); ++i)
    {
        const Scenario & s = m_tests[static_cast<size_t>(m_queue[i])].scenario;
        out << "| " << ++n << " | " << markdownCell(s.category) << " | " << markdownCell(s.name) << " | " << tr("not run (stopped)") << " |\n";
    }

    // Tests the device cannot run
    const QStringList functions = deviceFunctions();
    QStringList notApplicable;
    for (size_t i = 0; i < m_tests.size(); ++i)
    {
        const QStringList missing = TestSuite::missing(m_tests[i].scenario, functions);
        if (missing.isEmpty()) continue;
        QStringList names;
        for (const auto & f : missing) names << TestSuite::functionName(f);
        notApplicable << QStringLiteral("- %1 (%2)").arg(m_tests[i].scenario.name, names.join(QStringLiteral(", ")));
    }
    if (!notApplicable.isEmpty())
        out << "\n" << tr("Not applicable to the device (function not selected):") << "\n\n" << notApplicable.join(QLatin1Char('\n')) << "\n";

    // Details: the checks on the device and the expected results on sACNView's receiver
    out << "\n## " << tr("Details") << "\n";
    n = 0;
    for (const auto & r : m_records)
    {
        ++n;
        if (!r.run) continue;
        const Scenario & s = r.scenario;
        out << "\n### " << n << ". " << s.name << " - " << TestSuite::outcomeName(r.outcome) << "\n\n";
        if (!s.description.isEmpty()) out << s.description << "\n\n";
        out << "| t (ms) | " << tr("Verification") << " | " << tr("Result") << " | " << tr("Detail") << " |\n|---|---|---|---|\n";
        for (const auto & res : r.results)
        {
            if (!res.expect || res.index < 0 || static_cast<size_t>(res.index) >= s.steps.size()) continue;
            const ScenarioStep & step = s.steps[static_cast<size_t>(res.index)];
            const QString what = res.check ? tr("Device: %1").arg(s.text(step)) : tr("sACNView: %1").arg(step.describe());
            const QString result = res.skipped ? tr("skipped") : res.passed ? tr("passed") : tr("FAILED");
            out << "| " << step.t << " | " << markdownCell(what) << " | " << result << " | " << markdownCell(res.detail) << " |\n";
        }
    }
    out.flush();
    return md;
}

void ReceiverTestWindow::saveReport()
{
    if (m_records.empty()) return;
    const QString fileName = QFileDialog::getSaveFileName(
        this,
        tr("Save receiver test report"),
        QStringLiteral("receiver-test-%1.md").arg(m_startedAt.toString(QStringLiteral("yyyyMMdd-HHmm"))),
        tr("Markdown (*.md);;All files (*)"));
    if (fileName.isEmpty()) return;
    QSaveFile file(fileName);
    if (!file.open(QIODevice::WriteOnly) || file.write(report().toUtf8()) < 0 || !file.commit())
    {
        QMessageBox::warning(this, windowTitle(), tr("Cannot save %1:\n%2").arg(QFileInfo(fileName).fileName(), file.errorString()));
        return;
    }
    log(tr("Report saved: %1").arg(QDir::toNativeSeparators(fileName)));
}
