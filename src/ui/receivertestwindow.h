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
#pragma once

// Receiver Test window (roadmap R2.5, docs/test-ricevitore.md): runs a selection of the receiver
// test suite against a device under test, with manual checks answered by the operator and,
// optionally, the reference receiver, and writes a report.

#include "scenario.h"
#include "scenariorunner.h"
#include "testsuite.h"

#include <QMap>
#include <QPointer>
#include <QThread>
#include <QTimer>
#include <QWidget>

#include <vector>

class QCheckBox;
class QComboBox;
class QGroupBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QRadioButton;
class QSpinBox;
class QTreeWidget;
class QTreeWidgetItem;

class ReceiverTestWindow : public QWidget
{
    Q_OBJECT

public:

    explicit ReceiverTestWindow(QWidget * parent = nullptr);
    ~ReceiverTestWindow() override;

    // How the results are verified
    enum Verification
    {
        DeviceAndReference, // manual checks + sACNView's receiver
        DeviceOnly, // manual checks
        ReferenceOnly // sACNView's receiver, no questions
    };

private slots:
    void start();
    void stop();
    void saveReport();
    void addFolder();
    void selectAll(bool on);
    void updateCompatibility();
    void showDescription();
    void answer(int verdict);

    void onStepExecuted(const ScenarioStepResult & result);
    void onCheckRequested(int run, int index, const QString & question);
    void onNoteShown(int run, int index, const QString & text);
    void onTestFinished(bool allPassed, bool aborted);

private:

    struct Record
    {
        int test = -1; // index in m_tests
        TestSuite::Outcome outcome = TestSuite::Outcome::NotVerified;
        bool run = false; // false: not run (reason in note)
        QString note;
        Scenario scenario; // as run (retargeted)
        std::vector<ScenarioStepResult> results;
    };

    enum class Pending
    {
        None,
        Check, // a check of the running test
        Setup // the operator must change the device merge mode before the next test
    };

    void addTests(const std::vector<SuiteTest> & tests);
    QStringList deviceFunctions() const;
    QHostAddress destination() const;
    void startNext();
    void runCurrent();
    void advance();
    void finishAll(bool stopped);
    void record(Record r);
    void showPanel(const QString & title, const QString & text, bool setup);
    void hidePanel();
    void updateControls();
    void releaseRunner();
    void log(const QString & text);
    void loadSettings();
    void saveSettings() const;
    QString report() const;

    // Device under test
    QRadioButton * m_rbMulticast;
    QRadioButton * m_rbUnicast;
    QLineEdit * m_leAddress;
    QSpinBox * m_sbBase;
    QMap<QString, QCheckBox *> m_functions; // "htp", "ltp", "pap", "sync"
    QComboBox * m_cbVerification;

    // Tests
    QTreeWidget * m_tree;
    QLabel * m_lblDescription;
    QPushButton * m_btnAll;
    QPushButton * m_btnNone;
    QPushButton * m_btnAddFolder;

    // Check panel
    QGroupBox * m_gbCheck;
    QLabel * m_lblQuestion;
    QLabel * m_lblNote;
    QLineEdit * m_leNote;
    QPushButton * m_btnPass;
    QPushButton * m_btnFail;
    QPushButton * m_btnSkip;

    QPushButton * m_btnStart;
    QPushButton * m_btnStop;
    QPushButton * m_btnReport;
    QLabel * m_lblStatus;
    QPlainTextEdit * m_log;

    std::vector<SuiteTest> m_tests;
    std::vector<QTreeWidgetItem *> m_items; // one per test

    // Execution
    QThread m_thread;
    QTimer m_nextTimer; // pause between two tests
    QPointer<ScenarioRunner> m_runner;
    std::vector<int> m_queue; // tests to run, in order
    size_t m_pos = 0;
    Pending m_pending = Pending::None;
    QString m_deviceMerge; // merge mode the device is set to ("htp", "ltp", empty: unknown)
    bool m_stopRequested = false;
    bool m_running = false;
    std::vector<Record> m_records;
    Scenario m_current; // scenario of the running test (retargeted)
    // Configuration of the last execution, for the report
    QString m_reportHeader;
    QDateTime m_startedAt;
    QDateTime m_finishedAt;
};
