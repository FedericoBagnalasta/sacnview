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

#include "scenariorunner.h"

#include "sacnlistener.h"
#include "sacnsender.h"
#include "sacnsyncmaster.h"

#include <algorithm>

// -------------------------------------------------------------------------------------------
// ListenerReceiver
// -------------------------------------------------------------------------------------------

void ListenerReceiver::prepare(const QList<quint16> & universes)
{
    for (quint16 universe : universes)
        if (!m_listeners.contains(universe)) m_listeners.insert(universe, sACNManager::Instance().getListener(universe));
}

ScenarioReceiver::Address ListenerReceiver::read(quint16 universe, int address0)
{
    Address a;
    const auto listener = m_listeners.value(universe);
    if (!listener) return a;
    const sACNMergedAddress merged = listener->mergedLevel(address0);
    a.level = merged.level;
    if (merged.winningSource)
    {
        a.hasWinner = true;
        a.winner = merged.winningSource->src_cid;
    }
    return a;
}

// -------------------------------------------------------------------------------------------
// ScenarioRunner
// -------------------------------------------------------------------------------------------

std::atomic_bool ScenarioRunner::s_busy{false};

ScenarioRunner::ScenarioRunner(const Scenario & scenario, ScenarioReceiver * receiver, QObject * parent)
    : QObject(parent), m_scenario(scenario), m_receiver(receiver), m_timer(this)
{
    qRegisterMetaType<ScenarioStepResult>("ScenarioStepResult");
    m_timer.setSingleShot(true);
    m_timer.setTimerType(Qt::PreciseTimer);
    connect(&m_timer, &QTimer::timeout, this, &ScenarioRunner::onTimer);

    // One CID per source, the same in every run; a fixed "cid" can be shared by sources (R5.6)
    m_sources.resize(m_scenario.sources.size());
    for (size_t i = 0; i < m_sources.size(); ++i)
    {
        const QString & fixed = m_scenario.sources[i].cid;
        m_sources[i].cid = fixed.isEmpty() ? CID::CreateCid() : CID::StringToCID(fixed.toLatin1().constData());
    }
}

ScenarioRunner::~ScenarioRunner()
{
    if (isRunning()) stop();
}

QString ScenarioRunner::sourceId(const CID & cid) const
{
    for (size_t i = 0; i < m_sources.size(); ++i)
        if (m_sources[i].cid == cid) return m_scenario.sources[i].id;
    return {};
}

void ScenarioRunner::start()
{
    if (isRunning()) return;
    m_results.clear();
    m_run = m_runsDone = m_runsPassed = 0;

    // Another runner (Scenario or Receiver Test window) is changing the preferences and sync faults
    if (s_busy.exchange(true))
    {
        emit message(tr("Another scenario or receiver test is running: stop it first"));
        // Queued: a caller that connects to finished and then enters its event loop still gets it
        QMetaObject::invokeMethod(this, [this]() { emit finished(false, true); }, Qt::QueuedConnection);
        return;
    }

    // Reference receiver settings for the scenario, restored at the end
    auto & prefs = Preferences::Instance();
    m_savedMerge = prefs.GetRxMergeMode();
    m_savedApplySync = prefs.GetRxApplySync();
    m_savedEtcDd = prefs.GetETCDD();
    m_savedMergeIllegal = prefs.GetMergeIllegalPriorities();
    m_savedSecureOnly = prefs.GetPathwaySecureRxDataOnly();
    const auto merge = m_mergeOverride >= 0 ? static_cast<Preferences::RxMergeMode>(m_mergeOverride) : m_scenario.merge;
    prefs.SetRxMergeMode(merge);
    prefs.SetRxApplySync(m_scenario.applySync);
    prefs.SetETCDD(true);
    prefs.SetMergeIllegalPriorities(false);
    prefs.SetPathwaySecureRxDataOnly(false);
    if (m_referenceEnabled)
        m_receiver->prepare(m_scenario.expectedUniverses());
    else
        emit message(tr("Reference receiver not used: the expect steps are skipped"));

    createSources();
    emit message(tr("Reference receiver: %1, sync %2. Preroll %3 ms")
                     .arg(merge == Preferences::RxMergeMode::LTP ? QStringLiteral("LTP") : QStringLiteral("HTP"))
                     .arg(m_scenario.applySync ? tr("applied") : tr("not applied"))
                     .arg(m_scenario.prerollMs));

    m_phase = Phase::Preroll;
    m_timer.start(m_scenario.prerollMs);
}

void ScenarioRunner::stop()
{
    if (!isRunning()) return;
    m_timer.stop();
    emit message(tr("Stopped"));
    finish(true);
}

void ScenarioRunner::answerCheck(int verdict, const QString & note)
{
    if (m_phase != Phase::WaitingCheck) return;
    m_pausedMs += m_clock.elapsed() - m_checkStartedAt;

    ScenarioStepResult result = m_pendingCheck;
    result.passed = verdict != Failed;
    result.skipped = verdict == Skipped;
    result.detail = verdict == Passed ? tr("passed on the device") : verdict == Failed ? tr("FAILED on the device") : tr("skipped");
    if (!note.trimmed().isEmpty()) result.detail += QStringLiteral(": %1").arg(note.trimmed());
    if (!result.passed) m_runPassed = false;
    m_results.push_back(result);
    emit stepExecuted(result);

    m_phase = Phase::Running;
    onTimer();
}

void ScenarioRunner::createSources()
{
    for (size_t i = 0; i < m_sources.size(); ++i)
    {
        const ScenarioSource & cfg = m_scenario.sources[i];
        SourceState & s = m_sources[i];
        s.sender = std::make_unique<sACNSentUniverse>(cfg.universe);
        s.sender->setTransmitTimeoutEnabled(false); // only the steps of the scenario stop a source
        s.sender->setCID(s.cid);
        s.sender->setName(cfg.name);
        s.sender->setPerSourcePriority(cfg.priority);
        s.pap = cfg.pap;
        s.sender->setPerChannelPriorities(s.pap.data());
        s.sender->setPriorityMode(cfg.priorityMode);
        s.sender->setSynchronization(cfg.sync);
        s.sender->setForceSync(cfg.forceSync);
        s.sender->setSlotCount(cfg.slotCount);
        s.sender->setUnicastAddress(cfg.unicast);
        s.sender->setPreview(cfg.preview);
        s.sender->setDmxStartDelay(cfg.dmxStartDelay);
        s.sender->setPapSlotCount(cfg.papSlotCount);
        s.sender->setPapRate(static_cast<float>(cfg.papRate));
        s.sender->setDmxSuspended(false);
        s.sender->setPapSuspended(false);
        s.levels.fill(0);
    }
}

void ScenarioRunner::beginRun()
{
    ++m_run;
    m_runPassed = true;
    m_next = 0;

    // Every run starts from the configuration in the file
    for (size_t i = 0; i < m_sources.size(); ++i)
    {
        const ScenarioSource & cfg = m_scenario.sources[i];
        SourceState & s = m_sources[i];
        s.levels.fill(0);
        s.pap = cfg.pap;
        s.sender->setPerSourcePriority(cfg.priority);
        s.sender->setPerChannelPriorities(s.pap.data());
        s.sender->setPriorityMode(cfg.priorityMode);
        s.sender->setSynchronization(cfg.sync);
        s.sender->setForceSync(cfg.forceSync);
        s.sender->setPreview(cfg.preview);
        s.sender->setDmxStartDelay(cfg.dmxStartDelay);
        s.sender->setPapSlotCount(cfg.papSlotCount);
        s.sender->setPapRate(static_cast<float>(cfg.papRate));
        s.sender->setDmxSuspended(false);
        s.sender->setPapSuspended(false);
    }

    m_phase = Phase::Running;
    emit runStarted(m_run);
    m_pausedMs = 0;
    m_clock.start();
    onTimer();
}

void ScenarioRunner::onTimer()
{
    switch (m_phase)
    {
        case Phase::Idle: return;
        case Phase::Preroll:
        case Phase::Gap: beginRun(); return;
        case Phase::WaitingCheck: return; // answerCheck() goes on
        case Phase::Running: break;
    }

    // Execute every step that is due, then wait for the next one
    while (m_next < m_scenario.steps.size() && m_scenario.steps[m_next].t <= now())
    {
        execute(m_scenario.steps[m_next], static_cast<int>(m_next));
        ++m_next;
        if (m_phase != Phase::Running) return; // stopped from a slot connected to stepExecuted
    }
    if (m_next >= m_scenario.steps.size())
        endRun();
    else
        scheduleNext();
}

void ScenarioRunner::scheduleNext()
{
    const qint64 wait = m_scenario.steps[m_next].t - now();
    m_timer.start(static_cast<int>(std::max<qint64>(0, wait)));
}

void ScenarioRunner::execute(const ScenarioStep & step, int index)
{
    ScenarioStepResult result;
    result.run = m_run;
    result.index = index;
    result.planned = step.t;
    result.actual = now();

    // Operator steps
    if (step.type == ScenarioStep::Type::Note)
    {
        result.detail = m_scenario.text(step);
        m_results.push_back(result);
        emit stepExecuted(result);
        emit noteShown(m_run, index, result.detail);
        return;
    }
    if (step.type == ScenarioStep::Type::Check)
    {
        result.check = true;
        result.expect = true;
        if (!m_manualChecks)
        {
            result.skipped = true;
            result.detail = tr("not asked (no manual checks)");
            m_results.push_back(result);
            emit stepExecuted(result);
            return;
        }
        // The timeline stops until answerCheck(); the sources keep sending their current state
        m_pendingCheck = result;
        m_checkStartedAt = m_clock.elapsed();
        m_phase = Phase::WaitingCheck;
        m_timer.stop();
        emit checkRequested(m_run, index, m_scenario.text(step));
        return;
    }
    if (step.isExpect() && !m_referenceEnabled)
    {
        result.expect = true;
        result.skipped = true;
        result.detail = tr("not evaluated (reference receiver not used)");
        m_results.push_back(result);
        emit stepExecuted(result);
        return;
    }

    if (step.isExpect())
    {
        const ScenarioStepResult evaluated = evaluate(step);
        result.expect = true;
        result.passed = evaluated.passed;
        result.detail = evaluated.detail;
        if (!result.passed) m_runPassed = false;
    }
    else
    {
        // Fault injection on the synchronization of an address (no source)
        switch (step.type)
        {
            case ScenarioStep::Type::SyncFault:
                CStreamServer::getInstance()->setSyncFault(step.syncAddress, step.syncFault);
                m_syncFaultAddresses.insert(step.syncAddress);
                break;
            case ScenarioStep::Type::SyncSkip:
                CStreamServer::getInstance()->skipSyncSequence(step.syncAddress, static_cast<quint8>(step.value));
                m_syncSkipAddresses.insert(step.syncAddress); // a jump not used yet is dropped at the end
                break;
            case ScenarioStep::Type::SyncMaster:
            {
                auto & master = m_syncMasters[step.syncAddress];
                if (step.rate <= 0)
                {
                    if (master) master->stop();
                    break;
                }
                if (!master)
                {
                    master = std::make_unique<sACNSyncMaster>();
                    master->setAddress(step.syncAddress);
                }
                master->setDestination(step.destination);
                master->setRateHz(step.rate);
                master->start();
                break;
            }
            default: break;
        }
        for (const QString & id : step.sources)
        {
            const int i = m_scenario.sourceIndex(id);
            if (i < 0) continue;
            SourceState & s = m_sources[static_cast<size_t>(i)];
            sACNSentUniverse & tx = *s.sender;
            switch (step.type)
            {
                case ScenarioStep::Type::Start:
                    if (!tx.isSending())
                    {
                        // The levels in the first packet: started first, it went out with all 0
                        tx.startSending(tx.isPreview(), QByteArray(reinterpret_cast<const char *>(s.levels.data()), tx.slotCount()));
                    }
                    break;
                case ScenarioStep::Type::Stop:
                    if (tx.isSending()) tx.stopSending(step.terminate);
                    break;
                case ScenarioStep::Type::Levels:
                    std::fill(s.levels.begin() + step.first - 1, s.levels.begin() + step.last, static_cast<quint8>(step.value));
                    if (tx.isSending()) tx.setLevel(s.levels.data(), tx.slotCount());
                    break;
                case ScenarioStep::Type::Priority: tx.setPerSourcePriority(static_cast<quint8>(step.value)); break;
                case ScenarioStep::Type::Pap:
                    std::fill(s.pap.begin() + step.first - 1, s.pap.begin() + step.last, static_cast<quint8>(step.value));
                    tx.setPerChannelPriorities(s.pap.data());
                    break;
                case ScenarioStep::Type::PriorityMode: tx.setPriorityMode(step.mode); break;
                case ScenarioStep::Type::Sync: tx.setSynchronization(step.syncAddress); break;
                case ScenarioStep::Type::ForceSync: tx.setForceSync(step.flag); break;
                case ScenarioStep::Type::Preview: tx.setPreview(step.flag); break;
                case ScenarioStep::Type::PapSuspend: tx.setPapSuspended(step.flag); break;
                case ScenarioStep::Type::DmxSuspend: tx.setDmxSuspended(step.flag); break;
                case ScenarioStep::Type::Pause: tx.pause(step.value); break;
                case ScenarioStep::Type::TerminateResume: tx.terminateAndResume(step.value); break;
                case ScenarioStep::Type::Sequence: tx.injectSequenceFault(step.sequenceFault, step.value); break;
                default: break;
            }
        }
    }

    m_results.push_back(result);
    emit stepExecuted(result);
}

QString ScenarioRunner::winnerName(const ScenarioReceiver::Address & a) const
{
    if (!a.hasWinner) return tr("no source");
    const QString id = sourceId(a.winner);
    return id.isEmpty() ? tr("another source") : id;
}

ScenarioStepResult ScenarioRunner::evaluate(const ScenarioStep & step)
{
    ScenarioStepResult r;
    r.passed = true;
    const CID expectedWinner = step.winner.isEmpty() ? CID() : m_sources[static_cast<size_t>(m_scenario.sourceIndex(step.winner))].cid;

    int mismatches = 0;
    QString firstMismatch;
    ScenarioReceiver::Address firstRead;
    for (int address = step.first; address <= step.last; ++address)
    {
        const ScenarioReceiver::Address a = m_receiver->read(step.universe, address - 1);
        if (address == step.first) firstRead = a;
        const bool levelOk = (step.value < 0) ? (a.level < 0) : (a.level == step.value);
        const bool winnerOk = step.winner.isEmpty() || (a.hasWinner && a.winner == expectedWinner);
        if (levelOk && winnerOk) continue;
        if (++mismatches == 1)
        {
            firstMismatch = tr("address %1: %2 from %3")
                                .arg(address)
                                .arg(a.level < 0 ? tr("nothing") : QString::number(a.level))
                                .arg(winnerName(a));
        }
    }

    if (mismatches == 0)
    {
        r.detail = tr("%1 from %2")
                       .arg(firstRead.level < 0 ? tr("nothing") : QString::number(firstRead.level))
                       .arg(winnerName(firstRead));
    }
    else
    {
        r.passed = false;
        r.detail = tr("%1 of %2 addresses differ, %3")
                       .arg(mismatches)
                       .arg(step.last - step.first + 1)
                       .arg(firstMismatch);
    }
    return r;
}

void ScenarioRunner::endRun()
{
    stopAllSources();
    ++m_runsDone;
    if (m_runPassed) ++m_runsPassed;
    resetSyncInjection();
    emit runFinished(m_run, m_runPassed);

    if (m_run < m_repeat)
    {
        // Gap: the reference receiver loses the sources before they start again
        m_phase = Phase::Gap;
        m_timer.start(m_gapMs);
    }
    else
        finish(false);
}

void ScenarioRunner::stopAllSources()
{
    for (auto & s : m_sources)
        if (s.sender && s.sender->isSending()) s.sender->stopSending(true);
}

void ScenarioRunner::resetSyncInjection()
{
    for (const quint16 address : m_syncFaultAddresses) CStreamServer::getInstance()->clearSyncFault(address);
    m_syncFaultAddresses.clear();
    // Only the jump: the other faults of the address may have been set by hand (Sync Faults window)
    for (const quint16 address : m_syncSkipAddresses) CStreamServer::getInstance()->clearSyncSkip(address);
    m_syncSkipAddresses.clear();
    m_syncMasters.clear();
}

void ScenarioRunner::finish(bool aborted)
{
    stopAllSources();
    for (auto & s : m_sources) s.sender.reset();
    resetSyncInjection();
    m_receiver->release();
    Preferences::Instance().SetRxMergeMode(m_savedMerge);
    Preferences::Instance().SetRxApplySync(m_savedApplySync);
    Preferences::Instance().SetETCDD(m_savedEtcDd);
    Preferences::Instance().SetMergeIllegalPriorities(m_savedMergeIllegal);
    Preferences::Instance().SetPathwaySecureRxDataOnly(m_savedSecureOnly);
    s_busy = false; // finish() is reached only by the runner that started
    m_phase = Phase::Idle;
    const bool allPassed = !aborted && m_runsDone == m_repeat && m_runsPassed == m_runsDone;
    emit finished(allPassed, aborted);
}

QString ScenarioRunner::resultsCsv() const
{
    auto quote = [](QString s) { return QStringLiteral("\"%1\"").arg(s.replace(QLatin1Char('"'), QStringLiteral("\"\""))); };
    QString csv = QStringLiteral("Run,Step,Planned (ms),Actual (ms),Delay (ms),Action,Result,Detail\r\n");
    for (const auto & r : m_results)
    {
        const ScenarioStep & step = m_scenario.steps[static_cast<size_t>(r.index)];
        csv += QStringLiteral("%1,%2,%3,%4,%5,%6,%7,%8\r\n")
                   .arg(r.run)
                   .arg(step.line)
                   .arg(r.planned)
                   .arg(r.actual)
                   .arg(r.actual - r.planned)
                   .arg(quote(step.describe()))
                   .arg(r.expect ? (r.skipped ? QStringLiteral("skipped") : r.passed ? QStringLiteral("passed") : QStringLiteral("FAILED")) : QStringLiteral("done"))
                   .arg(quote(r.detail));
    }
    return csv;
}
