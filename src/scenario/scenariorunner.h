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

// Runs a Scenario (roadmap R2, docs/scenari.md): creates one sACNSentUniverse per source, executes
// the actions at their times and evaluates the expect steps on a reference receiver.

#include "scenario.h"
#include "CID.h"
#include "streamingacn.h"

#include <QElapsedTimer>
#include <QObject>
#include <QTimer>

#include <atomic>
#include <map>
#include <memory>
#include <set>
#include <vector>

class sACNSentUniverse;
class sACNSyncMaster;

// Where the expect steps read the merge result
class ScenarioReceiver
{
public:

    struct Address
    {
        int level = -1; // -1: no source
        bool hasWinner = false;
        CID winner;
    };

    virtual ~ScenarioReceiver() = default;
    // Start listening to the universes (before the preroll)
    virtual void prepare(const QList<quint16> & universes) = 0;
    // address0: 0-511
    virtual Address read(quint16 universe, int address0) = 0;
    virtual void release() = 0;
};

// The application's listeners (sACNManager), as in the Universe View
class ListenerReceiver : public ScenarioReceiver
{
public:

    void prepare(const QList<quint16> & universes) override;
    Address read(quint16 universe, int address0) override;
    void release() override { m_listeners.clear(); }

private:

    QHash<quint16, sACNManager::tListener> m_listeners;
};

struct ScenarioStepResult
{
    int run = 0; // 1-based
    int index = -1; // in Scenario::steps
    qint64 planned = 0; // ms from the start of the run
    qint64 actual = 0; // ms from the start of the run, when executed
    bool expect = false;
    bool passed = true; // actions: always true
    QString detail; // expect: what was read; check: the answer and the operator's note
    bool check = false; // a check step (manual verification on the device under test)
    bool skipped = false; // expect without reference receiver, check not asked or skipped: neither passed nor failed
};
Q_DECLARE_METATYPE(ScenarioStepResult)

class ScenarioRunner : public QObject
{
    Q_OBJECT

public:

    // Takes ownership of receiver
    ScenarioRunner(const Scenario & scenario, ScenarioReceiver * receiver, QObject * parent = nullptr);
    ~ScenarioRunner() override;

    // Before start()
    void setRepeat(int runs) { m_repeat = qMax(1, runs); }
    void setGapMs(int ms) { m_gapMs = qMax(0, ms); }
    // Reference receiver merge mode instead of the scenario's (-1: the scenario's)
    void setMergeOverride(int mode) { m_mergeOverride = mode; }
    // Check steps: true = the run waits for answerCheck(); false = recorded as skipped (default)
    void setManualChecks(bool on) { m_manualChecks = on; }
    // Expect steps: false = recorded as skipped, the reference receiver is not used (e.g. sources
    // sent in unicast to the device under test, which the reference receiver does not see)
    void setReferenceEnabled(bool on) { m_referenceEnabled = on; }

    const Scenario & scenario() const { return m_scenario; }
    bool isRunning() const { return m_phase != Phase::Idle; }
    // A runner (of any window) is using the reception preferences: they must not be edited meanwhile
    static bool isBusy() { return s_busy; }
    const std::vector<ScenarioStepResult> & results() const { return m_results; }
    int runsPassed() const { return m_runsPassed; }
    int runsDone() const { return m_runsDone; }
    // Source id of a CID used by this runner (empty if not one of its sources)
    QString sourceId(const CID & cid) const;

    // Results as CSV (one row per executed step)
    QString resultsCsv() const;

public slots:
    void start();
    void stop(); // abort: sources stopped with Stream_Terminated
    // Answer to the pending check (see checkRequested); note: free text for the report
    void answerCheck(int verdict, const QString & note);

signals:
    void runStarted(int run);
    void stepExecuted(const ScenarioStepResult & result);
    void runFinished(int run, bool passed);
    void finished(bool allPassed, bool aborted);
    void message(const QString & text);
    // A check step waits for answerCheck(): the timeline is paused, the sources keep sending
    void checkRequested(int run, int index, const QString & question);
    void noteShown(int run, int index, const QString & text);

private slots:
    void onTimer();

private:

    enum class Phase
    {
        Idle,
        Preroll,
        Running,
        Gap,
        WaitingCheck
    };

public:
    enum Verdict
    {
        Passed,
        Failed,
        Skipped
    };

private:
    struct SourceState
    {
        std::unique_ptr<sACNSentUniverse> sender;
        CID cid;
        std::array<quint8, MAX_DMX_ADDRESS> levels = {};
        std::array<quint8, MAX_DMX_ADDRESS> pap = {};
    };

    void beginRun();
    void scheduleNext();
    void execute(const ScenarioStep & step, int index);
    ScenarioStepResult evaluate(const ScenarioStep & step);
    void endRun();
    void finish(bool aborted);
    void stopAllSources();
    // Sync faults and sync masters of the scenario back to normal
    void resetSyncInjection();
    void createSources();
    QString winnerName(const ScenarioReceiver::Address & a) const;

    Scenario m_scenario;
    std::unique_ptr<ScenarioReceiver> m_receiver;
    std::vector<SourceState> m_sources;
    std::vector<ScenarioStepResult> m_results;
    std::set<quint16> m_syncFaultAddresses; // addresses whose sync faults the scenario set
    std::set<quint16> m_syncSkipAddresses; // addresses with a syncSkip step (only the jump is dropped)
    std::map<quint16, std::unique_ptr<sACNSyncMaster>> m_syncMasters;
    QTimer m_timer;
    QElapsedTimer m_clock;
    Phase m_phase = Phase::Idle;
    size_t m_next = 0;
    int m_repeat = 1;
    int m_gapMs = 1500;
    int m_mergeOverride = -1;
    bool m_manualChecks = false;
    bool m_referenceEnabled = true;
    // Time spent waiting for check answers in the current run, left out of the timeline
    qint64 m_pausedMs = 0;
    qint64 m_checkStartedAt = 0;
    ScenarioStepResult m_pendingCheck;
    qint64 now() const { return m_clock.elapsed() - m_pausedMs; }
    int m_run = 0;
    int m_runsDone = 0;
    int m_runsPassed = 0;
    bool m_runPassed = true;
    // Only one runner at a time changes the receive preferences and the sync faults (a second one
    // would save the first one's values and restore them at its end): start() refuses otherwise
    static std::atomic_bool s_busy;
    // Reference receiver settings before the scenario, restored at the end
    Preferences::RxMergeMode m_savedMerge = Preferences::RxMergeMode::HTP;
    bool m_savedApplySync = false;
    bool m_savedEtcDd = true;
    bool m_savedMergeIllegal = false;
    bool m_savedSecureOnly = false;
};
