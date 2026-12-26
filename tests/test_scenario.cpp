// Tests of the scenario sequencer (roadmap R2, docs/scenari.md): JSON format, and runs of
// scenarios over loopback against the reference receiver.
//
// The runs use real sources (sACNSentUniverse) that unicast to 127.0.0.3, a plain UDP socket
// bound there, and sACNListener objects that are not started (no sockets): the socket hands
// each datagram to the listener of its universe through processDatagram(). A timer does what
// the background timer of a started listener does (source expiration, merge). The listeners
// leave their sampling period at once, as an application listener does after the preroll.

#include "gtest/gtest.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QNetworkDatagram>
#include <QSet>
#include <QTimer>
#include <QUdpSocket>

#include <algorithm>
#include <functional>
#include <map>
#include <memory>

#include "sacn/sacnlistener.h"
#include "sacn/sacnsender.h"
#include "sacn/streamcommon.h"
#include "scenario/scenario.h"
#include "scenario/scenariorunner.h"
#include "scenario/testsuite.h"

namespace
{
    const QHostAddress kReceiverAddress(QStringLiteral("127.0.0.3"));

    // The example of docs/scenari.md (docs/scenari/ltp-due-sorgenti.json), universe %1
    const char * kLtpExample = R"({
  "name": "LTP - two sources at the same priority",
  "receiver": { "merge": "ltp" },
  "sources": {
    "A": { "universe": %1, "priority": 100, "name": "Scenario A" },
    "B": { "universe": %1, "priority": 100, "name": "Scenario B" }
  },
  "steps": [
    { "t": 0,    "do": "start", "source": ["A", "B"] },
    { "t": 1800, "do": "levels", "source": "A", "range": [1, 10], "value": 200 },
    { "t": 2000, "do": "levels", "source": "B", "range": [1, 10], "value": 50 },
    { "t": 2300, "expect": { "universe": %1, "range": [1, 10], "value": 50, "source": "B" } },
    { "t": 2400, "do": "stop", "source": "B", "terminate": false },
    { "t": 2600, "expect": { "universe": %1, "range": [1, 10], "value": 50, "source": "B" } },
    { "t": 5600, "expect": { "universe": %1, "range": [1, 10], "value": 200, "source": "A" } }
  ]
})";

    quint16 be16(const QByteArray & d, int offset)
    {
        return static_cast<quint16>((static_cast<quint8>(d[offset]) << 8) | static_cast<quint8>(d[offset + 1]));
    }

    // Reference receiver of the tests: listeners fed from a loopback socket
    class LoopbackReceiver : public ScenarioReceiver
    {
    public:

        LoopbackReceiver()
        {
            m_bound = m_socket.bind(kReceiverAddress, STREAM_IP_PORT, QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint);
            QObject::connect(&m_socket, &QUdpSocket::readyRead, [this]() { readPending(); });
            m_timer.setInterval(100);
            QObject::connect(&m_timer, &QTimer::timeout, [this]() {
                readPending();
                for (auto & l : m_listeners)
                {
                    QMetaObject::invokeMethod(l.second.get(), "checkSourceExpiration", Qt::DirectConnection);
                    QMetaObject::invokeMethod(l.second.get(), "performMerge", Qt::DirectConnection);
                    QMetaObject::invokeMethod(l.second.get(), "checkSyncLoss", Qt::DirectConnection);
                }
            });
        }

        bool bound() const { return m_bound; }

        void prepare(const QList<quint16> & universes) override
        {
            for (quint16 u : universes)
            {
                auto listener = std::make_unique<sACNListener>(u);
                QMetaObject::invokeMethod(listener.get(), "sampleExpiration", Qt::DirectConnection);
                m_listeners[u] = std::move(listener);
            }
            m_timer.start();
        }

        Address read(quint16 universe, int address0) override
        {
            readPending();
            Address a;
            auto it = m_listeners.find(universe);
            if (it == m_listeners.end()) return a;
            const sACNMergedAddress merged = it->second->mergedLevel(address0);
            a.level = merged.level;
            if (merged.winningSource)
            {
                a.hasWinner = true;
                a.winner = merged.winningSource->src_cid;
            }
            return a;
        }

        void release() override
        {
            m_timer.stop();
            m_listeners.clear();
        }

    private:

        void readPending()
        {
            while (m_socket.hasPendingDatagrams())
            {
                const QNetworkDatagram d = m_socket.receiveDatagram();
                const QByteArray data = d.data();
                if (data.size() < ROOT_VECTOR_ADDR + 4 || m_listeners.empty()) continue;
                const quint32 vector = (static_cast<quint32>(be16(data, ROOT_VECTOR_ADDR)) << 16) | be16(data, ROOT_VECTOR_ADDR + 2);
                sACNListener * target = nullptr;
                if (vector == VECTOR_ROOT_E131_DATA && data.size() > UNIVERSE_ADDR + 1)
                {
                    auto it = m_listeners.find(be16(data, UNIVERSE_ADDR));
                    if (it != m_listeners.end()) target = it->second.get();
                }
                else if (vector == VECTOR_ROOT_E131_EXTENDED)
                {
                    target = m_listeners.begin()->second.get(); // synchronization: notifies every listener
                }
                if (target) target->processDatagram(data, d.destinationAddress(), d.senderAddress());
            }
        }

        QUdpSocket m_socket;
        bool m_bound = false;
        QTimer m_timer;
        std::map<quint16, std::unique_ptr<sACNListener>> m_listeners;
    };

    Scenario parse(const QString & json)
    {
        Scenario s;
        QString error;
        EXPECT_TRUE(Scenario::fromJson(json.toUtf8(), s, error)) << error.toStdString();
        return s;
    }

    QString parseError(const QString & json)
    {
        Scenario s;
        QString error;
        EXPECT_FALSE(Scenario::fromJson(json.toUtf8(), s, error)) << "accepted: " << json.toStdString();
        return error;
    }

    // Runs the scenario in the test thread (sources unicast to the loopback receiver)
    struct RunOutcome
    {
        bool finished = false;
        bool allPassed = false;
        int runsPassed = 0;
        int runsDone = 0;
        std::vector<ScenarioStepResult> results;
        QString csv;
    };

    RunOutcome run(Scenario scenario, int runs, int mergeOverride = -1, const std::function<void(ScenarioRunner &)> & setup = {}, int extraMs = 0)
    {
        for (auto & s : scenario.sources) s.unicast = kReceiverAddress;
        auto * receiver = new LoopbackReceiver();
        EXPECT_TRUE(receiver->bound()) << "cannot bind 127.0.0.3:5568";

        RunOutcome outcome;
        ScenarioRunner runner(scenario, receiver);
        runner.setRepeat(runs);
        runner.setMergeOverride(mergeOverride);
        if (setup) setup(runner);
        QEventLoop loop;
        QObject::connect(&runner, &ScenarioRunner::finished, [&](bool allPassed, bool) {
            outcome.finished = true;
            outcome.allPassed = allPassed;
            loop.quit();
        });
        const int timeout = runs * static_cast<int>(scenario.duration() + 1500 + 1000) + scenario.prerollMs + 5000 + extraMs;
        QTimer::singleShot(timeout, &loop, &QEventLoop::quit);
        runner.start();
        loop.exec();
        if (!outcome.finished) runner.stop();
        outcome.runsPassed = runner.runsPassed();
        outcome.runsDone = runner.runsDone();
        outcome.results = runner.results();
        outcome.csv = runner.resultsCsv();
        return outcome;
    }

    void printFailures(const Scenario & scenario, const RunOutcome & o)
    {
        for (const auto & r : o.results)
            if (r.expect && !r.passed)
                ADD_FAILURE() << "run " << r.run << " step " << scenario.steps[static_cast<size_t>(r.index)].line << " at "
                              << r.actual << " ms: " << r.detail.toStdString();
    }
} // namespace

// -------------------------------------------------------------------------------------------
// Format
// -------------------------------------------------------------------------------------------

TEST(ScenarioFormat, ParsesSourcesReceiverAndSteps)
{
    const Scenario s = parse(QStringLiteral(R"({
      "name": "n", "description": "d",
      "receiver": { "merge": "ltp", "sync": true, "preroll": 500 },
      "sources": {
        "A": { "universe": 7, "priority": 120, "name": "Desk", "priorityMode": "perAddress",
               "pap": [ { "range": [1, 4], "value": 150 }, { "address": 9, "value": 0 } ],
               "sync": 70, "forceSync": true, "slotCount": 24, "unicast": "10.0.0.5", "preview": true }
      },
      "steps": [
        { "t": 300, "expect": { "universe": 7, "address": 3, "value": null } },
        { "t": 100, "do": "levels", "source": "A", "range": [2, 5], "value": 255 },
        { "t": 100, "do": "start", "source": ["A"] },
        { "t": 200, "do": "stop", "source": "A", "terminate": false },
        { "t": 200, "do": "priorityMode", "source": "A", "mode": "perSource" },
        { "t": 200, "do": "sync", "source": "A", "address": 0 },
        { "t": 200, "do": "forceSync", "source": "A", "value": false },
        { "t": 200, "do": "preview", "source": "A", "value": false },
        { "t": 200, "do": "pap", "source": "A", "address": 5, "value": 10 },
        { "t": 200, "do": "priority", "source": "A", "value": 0 }
      ]
    })"));
    EXPECT_EQ(QStringLiteral("n"), s.name);
    EXPECT_EQ(Preferences::RxMergeMode::LTP, s.merge);
    EXPECT_TRUE(s.applySync);
    EXPECT_EQ(500, s.prerollMs);
    ASSERT_EQ(1u, s.sources.size());
    const ScenarioSource & a = s.sources[0];
    EXPECT_EQ(QStringLiteral("Desk"), a.name);
    EXPECT_EQ(7, a.universe);
    EXPECT_EQ(120, a.priority);
    EXPECT_EQ(PriorityMode::PER_ADDRESS, a.priorityMode);
    EXPECT_EQ(150, a.pap[0]);
    EXPECT_EQ(150, a.pap[3]);
    EXPECT_EQ(120, a.pap[4]);
    EXPECT_EQ(0, a.pap[8]);
    EXPECT_EQ(70, a.sync);
    EXPECT_TRUE(a.forceSync);
    EXPECT_EQ(24, a.slotCount);
    EXPECT_EQ(QHostAddress(QStringLiteral("10.0.0.5")), a.unicast);
    EXPECT_TRUE(a.preview);

    ASSERT_EQ(10u, s.steps.size());
    // Sorted by time, file order kept at equal times
    EXPECT_EQ(ScenarioStep::Type::Levels, s.steps[0].type);
    EXPECT_EQ(ScenarioStep::Type::Start, s.steps[1].type);
    EXPECT_EQ(ScenarioStep::Type::Stop, s.steps[2].type);
    EXPECT_FALSE(s.steps[2].terminate);
    EXPECT_EQ(ScenarioStep::Type::Expect, s.steps[9].type);
    EXPECT_EQ(-1, s.steps[9].value);
    EXPECT_EQ(3, s.steps[9].first);
    EXPECT_EQ(3, s.steps[9].last);
    EXPECT_EQ(2, s.steps[0].first);
    EXPECT_EQ(5, s.steps[0].last);
    EXPECT_EQ(1, s.steps[9].line);
    EXPECT_EQ(300, s.duration());
}

TEST(ScenarioFormat, RejectsInvalidScenarios)
{
    const QString source = QStringLiteral(R"("sources": { "A": { "universe": 1 } })");
    auto withSteps = [&](const QString & steps) { return QStringLiteral("{ %1, \"steps\": [ %2 ] }").arg(source, steps); };

    EXPECT_TRUE(parseError(QStringLiteral("{ nope")).contains(QStringLiteral("JSON error")));
    EXPECT_TRUE(parseError(QStringLiteral("{ \"steps\": [] }")).contains(QStringLiteral("sources")));
    EXPECT_TRUE(parseError(QStringLiteral(R"({ "sources": { "A": { "universe": 0 } } })")).contains(QStringLiteral("universe")));
    EXPECT_TRUE(parseError(QStringLiteral(R"({ "sources": { "A": { "universe": 1, "prio": 5 } } })")).contains(QStringLiteral("unknown key \"prio\"")));
    EXPECT_TRUE(parseError(withSteps(R"({ "t": 0, "do": "start", "source": "X" })")).contains(QStringLiteral("step 1: unknown source \"X\"")));
    EXPECT_TRUE(parseError(withSteps(R"({ "t": 0, "do": "start", "source": "A" }, { "t": 5, "do": "fade", "source": "A" })")).contains(QStringLiteral("step 2: unknown action")));
    EXPECT_TRUE(parseError(withSteps(R"({ "t": 0, "do": "levels", "source": "A", "range": [5, 2], "value": 1 })")).contains(QStringLiteral("range")));
    EXPECT_TRUE(parseError(withSteps(R"({ "t": 0, "do": "levels", "source": "A", "value": 256 })")).contains(QStringLiteral("between 0 and 255")));
    // 201-255 accepted since phase 3c (roadmap R5.7)
    EXPECT_TRUE(parseError(withSteps(R"({ "t": 0, "do": "priority", "source": "A", "value": 256 })")).contains(QStringLiteral("between 0 and 255")));
    EXPECT_TRUE(parseError(withSteps(R"({ "t": -1, "do": "start", "source": "A" })")).contains(QStringLiteral("\"t\"")));
    EXPECT_TRUE(parseError(withSteps(R"({ "t": 0 })")).contains(QStringLiteral("\"do\" or \"expect\"")));
    EXPECT_TRUE(parseError(withSteps(R"({ "t": 0, "expect": { "universe": 1, "value": 3, "source": "Z" } })")).contains(QStringLiteral("unknown source \"Z\"")));
    EXPECT_TRUE(parseError(withSteps(R"({ "t": 0, "expect": { "universe": 1 } })")).contains(QStringLiteral("\"value\" is missing")));
}

TEST(ScenarioFormat, JsonRoundTrip)
{
    const Scenario s = parse(QString::fromLatin1(kLtpExample).arg(5));
    Scenario again;
    QString error;
    ASSERT_TRUE(Scenario::fromJson(s.toJson(), again, error)) << error.toStdString();
    EXPECT_EQ(s.toJson(), again.toJson());
    ASSERT_EQ(s.steps.size(), again.steps.size());
    for (size_t i = 0; i < s.steps.size(); ++i) EXPECT_EQ(s.steps[i].describe(), again.steps[i].describe());
}

// -------------------------------------------------------------------------------------------
// Runs over loopback
// -------------------------------------------------------------------------------------------

// Acceptance criterion of R2: the example passes in LTP 10 times in a row...
TEST(ScenarioRun, LtpExamplePassesTenRuns)
{
    const Scenario scenario = parse(QString::fromLatin1(kLtpExample).arg(4301));
    const RunOutcome o = run(scenario, 10);
    ASSERT_TRUE(o.finished) << "timeout";
    EXPECT_TRUE(o.allPassed);
    EXPECT_EQ(10, o.runsDone);
    EXPECT_EQ(10, o.runsPassed);
    printFailures(scenario, o);

    // Every step executed on time (the runner thread is the test thread here)
    ASSERT_EQ(10 * scenario.steps.size(), o.results.size());
    for (const auto & r : o.results) EXPECT_LT(r.actual - r.planned, 100) << "run " << r.run << " step " << r.index;
    EXPECT_TRUE(o.csv.startsWith(QStringLiteral("Run,Step,Planned (ms),Actual (ms),Delay (ms),Action,Result,Detail\r\n")));
}

// ...and fails in HTP (the reference receiver merge overridden)
TEST(ScenarioRun, LtpExampleFailsInHtp)
{
    const Scenario scenario = parse(QString::fromLatin1(kLtpExample).arg(4302));
    const RunOutcome o = run(scenario, 1, static_cast<int>(Preferences::RxMergeMode::HTP));
    ASSERT_TRUE(o.finished) << "timeout";
    EXPECT_FALSE(o.allPassed);
    ASSERT_EQ(scenario.steps.size(), o.results.size());
    // Step 4 (the first expect): A wins with 200 in HTP
    EXPECT_FALSE(o.results[3].passed);
    EXPECT_TRUE(o.results[3].detail.contains(QStringLiteral("200 from A"))) << o.results[3].detail.toStdString();
    // The last expect passes in HTP too
    EXPECT_TRUE(o.results.back().passed) << o.results.back().detail.toStdString();
    // Preferences restored
    EXPECT_EQ(Preferences::RxMergeMode::HTP, Preferences::Instance().GetRxMergeMode());
}

// Priority, preview and stop actions reach the reference receiver
TEST(ScenarioRun, PriorityPreviewAndStopActions)
{
    const Scenario scenario = parse(QStringLiteral(R"({
      "sources": {
        "A": { "universe": 4303, "priority": 100 },
        "B": { "universe": 4303, "priority": 100 }
      },
      "steps": [
        { "t": 0,    "do": "start", "source": ["A", "B"] },
        { "t": 1800, "do": "levels", "source": "A", "range": [1, 4], "value": 10 },
        { "t": 1800, "do": "levels", "source": "B", "range": [1, 4], "value": 50 },
        { "t": 2100, "expect": { "universe": 4303, "range": [1, 4], "value": 50, "source": "B" } },
        { "t": 2200, "do": "priority", "source": "A", "value": 150 },
        { "t": 2400, "expect": { "universe": 4303, "range": [1, 4], "value": 10, "source": "A" } },
        { "t": 2500, "do": "preview", "source": "A", "value": true },
        { "t": 2700, "expect": { "universe": 4303, "range": [1, 4], "value": 50, "source": "B" } },
        { "t": 2800, "do": "preview", "source": "A", "value": false },
        { "t": 3000, "expect": { "universe": 4303, "range": [1, 4], "value": 10, "source": "A" } },
        { "t": 3100, "do": "stop", "source": "A" },
        { "t": 3300, "expect": { "universe": 4303, "range": [1, 4], "value": 50, "source": "B" } },
        { "t": 3400, "do": "stop", "source": "B" },
        { "t": 3600, "expect": { "universe": 4303, "range": [1, 4], "value": null } }
      ]
    })"));
    const RunOutcome o = run(scenario, 1);
    ASSERT_TRUE(o.finished) << "timeout";
    EXPECT_TRUE(o.allPassed);
    printFailures(scenario, o);
}

// -------------------------------------------------------------------------------------------
// Sync fault injection (roadmap R3, docs/fault-injection-sync.md)
// -------------------------------------------------------------------------------------------

// A scenario with only a syncSkip on an address drops its pending jump at the end, and leaves the
// other faults of the address (set by hand in the Sync Faults window) as they were
TEST(ScenarioRun, SyncSkipOnlyKeepsManualFaults)
{
    constexpr quint16 kAddress = 4390;
    CStreamServer::SyncFault manual;
    manual.everyN = 3;
    CStreamServer::getInstance()->setSyncFault(kAddress, manual);

    const Scenario scenario = parse(QStringLiteral(R"({
      "sources": { "A": { "universe": 4391 } },
      "steps": [
        { "t": 0,   "do": "start", "source": "A" },
        { "t": 300, "do": "syncSkip", "address": 4390, "value": 5 },
        { "t": 600, "expect": { "universe": 4391, "value": 0 } }
      ]
    })"));
    const RunOutcome o = run(scenario, 1);
    ASSERT_TRUE(o.finished) << "timeout";
    EXPECT_EQ(3, CStreamServer::getInstance()->syncFault(kAddress).everyN) << "manual fault removed by the scenario";
    CStreamServer::getInstance()->clearSyncFault(kAddress);
}

// The reception and transmit preferences of the user do not change the result of a scenario, and are
// back at its end: 0xDD ignored, out-of-range priorities merged, transmit timeout of 1 s
TEST(ScenarioRun, UserPreferencesDoNotChangeTheResult)
{
    auto & prefs = Preferences::Instance();
    const auto savedTimeout = prefs.GetNumSecondsOfSacn();
    prefs.SetETCDD(false);
    prefs.SetMergeIllegalPriorities(true);
    prefs.SetPathwaySecureRxDataOnly(true);
    prefs.SetNumSecondsOfSacn(1);

    const Scenario scenario = parse(QStringLiteral(R"({
      "sources": {
        "A": { "universe": 4395, "priority": 100, "priorityMode": "perAddress", "pap": [ { "range": [1, 512], "value": 50 } ] },
        "B": { "universe": 4395, "priority": 80 },
        "C": { "universe": 4395, "priority": 220 }
      },
      "steps": [
        { "t": 0,    "do": "start", "source": ["A", "B", "C"] },
        { "t": 100,  "do": "levels", "source": "A", "value": 200 },
        { "t": 100,  "do": "levels", "source": "B", "value": 40 },
        { "t": 100,  "do": "levels", "source": "C", "value": 99 },
        { "t": 4500, "expect": { "universe": 4395, "value": 40, "source": "B" } }
      ]
    })"));
    bool busy = false;
    const RunOutcome o = run(scenario, 1, -1, [&](ScenarioRunner & r) {
        QObject::connect(&r, &ScenarioRunner::runStarted, [&](int) { busy = ScenarioRunner::isBusy(); });
    });
    ASSERT_TRUE(o.finished) << "timeout";
    EXPECT_TRUE(o.allPassed);
    printFailures(scenario, o);
    EXPECT_TRUE(busy);
    EXPECT_FALSE(ScenarioRunner::isBusy());

    EXPECT_FALSE(prefs.GetETCDD());
    EXPECT_TRUE(prefs.GetMergeIllegalPriorities());
    EXPECT_TRUE(prefs.GetPathwaySecureRxDataOnly());
    prefs.SetETCDD(true);
    prefs.SetMergeIllegalPriorities(false);
    prefs.SetPathwaySecureRxDataOnly(false);
    prefs.SetNumSecondsOfSacn(static_cast<int>(savedTimeout));
}

TEST(ScenarioFormat, SyncFaultActions)
{
    const Scenario s = parse(QStringLiteral(R"({
      "receiver": { "sync": true },
      "sources": { "A": { "universe": 1, "sync": 7 } },
      "steps": [
        { "t": 0,   "do": "start", "source": "A" },
        { "t": 100, "do": "syncFault", "address": 7, "suspended": true, "everyN": 3, "rate": 12.5, "delay": 40,
                    "beforeData": true, "duplicate": true, "sourceCid": true },
        { "t": 200, "do": "syncFault", "address": 7 },
        { "t": 300, "do": "syncSkip", "address": 7, "value": 5 },
        { "t": 400, "do": "syncMaster", "address": 8, "rate": 20, "unicast": "127.0.0.9" },
        { "t": 500, "do": "syncMaster", "address": 8, "rate": 0 }
      ]
    })"));
    ASSERT_EQ(6u, s.steps.size());
    const auto & f = s.steps[1].syncFault;
    EXPECT_EQ(ScenarioStep::Type::SyncFault, s.steps[1].type);
    EXPECT_EQ(7, s.steps[1].syncAddress);
    EXPECT_TRUE(s.steps[1].sources.isEmpty());
    EXPECT_TRUE(f.suspended && f.beforeData && f.duplicate && f.sourceCid);
    EXPECT_EQ(3, f.everyN);
    EXPECT_FLOAT_EQ(12.5f, f.rateHz);
    EXPECT_EQ(40, f.delayMs);
    EXPECT_TRUE(s.steps[2].syncFault.isDefault());
    EXPECT_EQ(ScenarioStep::Type::SyncSkip, s.steps[3].type);
    EXPECT_EQ(5, s.steps[3].value);
    EXPECT_EQ(ScenarioStep::Type::SyncMaster, s.steps[4].type);
    EXPECT_DOUBLE_EQ(20.0, s.steps[4].rate);
    EXPECT_EQ(QHostAddress(QStringLiteral("127.0.0.9")), s.steps[4].destination);
    EXPECT_DOUBLE_EQ(0.0, s.steps[5].rate);

    Scenario again;
    QString error;
    ASSERT_TRUE(Scenario::fromJson(s.toJson(), again, error)) << error.toStdString();
    EXPECT_EQ(s.toJson(), again.toJson());
    for (size_t i = 0; i < s.steps.size(); ++i) EXPECT_EQ(s.steps[i].describe(), again.steps[i].describe());

    const QString source = QStringLiteral(R"("sources": { "A": { "universe": 1 } })");
    auto withSteps = [&](const QString & steps) { return QStringLiteral("{ %1, \"steps\": [ %2 ] }").arg(source, steps); };
    EXPECT_TRUE(parseError(withSteps(R"({ "t": 0, "do": "syncFault", "address": 7, "source": "A" })")).contains(QStringLiteral("unknown key \"source\"")));
    EXPECT_TRUE(parseError(withSteps(R"({ "t": 0, "do": "syncFault", "suspended": true })")).contains(QStringLiteral("\"address\" is missing")));
    EXPECT_TRUE(parseError(withSteps(R"({ "t": 0, "do": "syncFault", "address": 7, "everyN": 0 })")).contains(QStringLiteral("everyN")));
    EXPECT_TRUE(parseError(withSteps(R"({ "t": 0, "do": "syncSkip", "address": 7, "value": 256 })")).contains(QStringLiteral("between 1 and 255")));
    EXPECT_TRUE(parseError(withSteps(R"({ "t": 0, "do": "syncMaster", "address": 7 })")).contains(QStringLiteral("\"rate\" is missing")));
    EXPECT_TRUE(parseError(withSteps(R"({ "t": 0, "do": "syncMaster", "address": 7, "rate": 0.05 })")).contains(QStringLiteral("at least 0.1")));
    EXPECT_TRUE(parseError(withSteps(R"({ "t": 0, "do": "syncMaster", "address": 7, "rate": 5, "unicast": "nope" })")).contains(QStringLiteral("IPv4")));
}

// Acceptance criterion of R3: sync suspended on two addresses. The receiver holds the new levels;
// when the sync is lost (2.5 s) Force_Sync 1 leaves sync mode and shows the levels, Force_Sync 0
// keeps holding; the sync back releases the held levels.
TEST(ScenarioRun, SyncSuspendedForceSyncZeroAndOne)
{
    const Scenario scenario = parse(QStringLiteral(R"({
      "receiver": { "sync": true },
      "sources": {
        "A": { "universe": 4310, "sync": 1510, "forceSync": false },
        "B": { "universe": 4311, "sync": 1511, "forceSync": true }
      },
      "steps": [
        { "t": 0,    "do": "start", "source": ["A", "B"] },
        { "t": 1800, "do": "levels", "source": ["A", "B"], "range": [1, 4], "value": 100 },
        { "t": 2100, "expect": { "universe": 4310, "range": [1, 4], "value": 100, "source": "A" } },
        { "t": 2100, "expect": { "universe": 4311, "range": [1, 4], "value": 100, "source": "B" } },
        { "t": 2200, "do": "syncFault", "address": 1510, "suspended": true },
        { "t": 2200, "do": "syncFault", "address": 1511, "suspended": true },
        { "t": 2300, "do": "levels", "source": ["A", "B"], "range": [1, 4], "value": 150 },
        { "t": 2700, "expect": { "universe": 4310, "range": [1, 4], "value": 100 } },
        { "t": 2700, "expect": { "universe": 4311, "range": [1, 4], "value": 100 } },
        { "t": 4000, "expect": { "universe": 4310, "range": [1, 4], "value": 100 } },
        { "t": 4000, "expect": { "universe": 4311, "range": [1, 4], "value": 100 } },
        { "t": 6000, "expect": { "universe": 4310, "range": [1, 4], "value": 100 } },
        { "t": 6000, "expect": { "universe": 4311, "range": [1, 4], "value": 150, "source": "B" } },
        { "t": 6100, "do": "syncFault", "address": 1510 },
        { "t": 6200, "do": "levels", "source": "A", "range": [1, 4], "value": 160 },
        { "t": 6600, "expect": { "universe": 4310, "range": [1, 4], "value": 160, "source": "A" } }
      ]
    })"));
    const RunOutcome o = run(scenario, 1);
    ASSERT_TRUE(o.finished) << "timeout";
    EXPECT_TRUE(o.allPassed);
    printFailures(scenario, o);
    // The faults set by the scenario are cleared at the end, the receiver preference restored
    EXPECT_TRUE(CStreamServer::getInstance()->syncFaults().empty());
    EXPECT_FALSE(Preferences::Instance().GetRxApplySync());
}

// -------------------------------------------------------------------------------------------
// Advanced PAP (roadmap R4.2, docs/pap-avanzato.md)
// -------------------------------------------------------------------------------------------

TEST(ScenarioFormat, AdvancedPapKeysAndActions)
{
    const Scenario s = parse(QStringLiteral(R"({
      "sources": { "A": { "universe": 1, "priorityMode": "perAddress", "pap": 255,
                          "dmxStartDelay": 300, "papSlotCount": 100, "papRate": 5 } },
      "steps": [
        { "t": 0,   "do": "start", "source": "A" },
        { "t": 100, "do": "papSuspend", "source": "A", "value": true },
        { "t": 200, "do": "dmxSuspend", "source": "A", "value": true },
        { "t": 300, "do": "pap", "source": "A", "address": 7, "value": 0 }
      ]
    })"));
    ASSERT_EQ(1u, s.sources.size());
    const ScenarioSource & a = s.sources.front();
    EXPECT_EQ(255, a.pap[0]);
    EXPECT_EQ(300, a.dmxStartDelay);
    EXPECT_EQ(100, a.papSlotCount);
    EXPECT_DOUBLE_EQ(5.0, a.papRate);
    ASSERT_EQ(4u, s.steps.size());
    EXPECT_EQ(ScenarioStep::Type::PapSuspend, s.steps[1].type);
    EXPECT_TRUE(s.steps[1].flag);
    EXPECT_EQ(ScenarioStep::Type::DmxSuspend, s.steps[2].type);

    Scenario again;
    QString error;
    ASSERT_TRUE(Scenario::fromJson(s.toJson(), again, error)) << error.toStdString();
    EXPECT_EQ(s.toJson(), again.toJson());

    const QString source = QStringLiteral(R"("sources": { "A": { "universe": 1 } })");
    auto withSteps = [&](const QString & steps) { return QStringLiteral("{ %1, \"steps\": [ %2 ] }").arg(source, steps); };
    EXPECT_TRUE(parseError(withSteps(R"({ "t": 0, "do": "pap", "source": "A", "value": 256 })")).contains(QStringLiteral("between 0 and 255")));
    EXPECT_TRUE(parseError(withSteps(R"({ "t": 0, "do": "papSuspend", "source": "A" })")).contains(QStringLiteral("\"value\" is missing")));
    EXPECT_TRUE(parseError(QStringLiteral(R"({ "sources": { "A": { "universe": 1, "papSlotCount": 513 } } })")).contains(QStringLiteral("papSlotCount")));
}

// Acceptance criterion of R4.2: the 0xDD of the winning source stops silently; after the 0xDD
// timeout the receiver uses its per-source priority (lower than the other source), and the
// 0xDD back makes it win again
TEST(ScenarioRun, PapSilentStopFallsBackToSourcePriority)
{
    const Scenario scenario = parse(QStringLiteral(R"({
      "sources": {
        "A": { "universe": 4320, "priority": 100, "priorityMode": "perAddress", "pap": 150 },
        "B": { "universe": 4320, "priority": 120 }
      },
      "steps": [
        { "t": 0,    "do": "start", "source": ["A", "B"] },
        { "t": 1800, "do": "levels", "source": "A", "range": [1, 4], "value": 10 },
        { "t": 1800, "do": "levels", "source": "B", "range": [1, 4], "value": 50 },
        { "t": 2100, "expect": { "universe": 4320, "range": [1, 4], "value": 10, "source": "A" } },
        { "t": 2200, "do": "papSuspend", "source": "A", "value": true },
        { "t": 2600, "expect": { "universe": 4320, "range": [1, 4], "value": 10, "source": "A" } },
        { "t": 5100, "expect": { "universe": 4320, "range": [1, 4], "value": 50, "source": "B" } },
        { "t": 5200, "do": "papSuspend", "source": "A", "value": false },
        { "t": 5600, "expect": { "universe": 4320, "range": [1, 4], "value": 10, "source": "A" } }
      ]
    })"));
    const RunOutcome o = run(scenario, 1);
    ASSERT_TRUE(o.finished) << "timeout";
    EXPECT_TRUE(o.allPassed);
    printFailures(scenario, o);
}

// -------------------------------------------------------------------------------------------
// Source fault injection (roadmap R5, docs/fault-injection.md)
// -------------------------------------------------------------------------------------------

TEST(ScenarioFormat, SourceFaultKeysAndActions)
{
    const Scenario s = parse(QStringLiteral(R"({
      "sources": {
        "A": { "universe": 1, "priority": 250, "cid": "{12345678-1234-1234-1234-123456789ABC}" },
        "B": { "universe": 2, "cid": "12345678-1234-1234-1234-123456789abc" }
      },
      "steps": [
        { "t": 0,   "do": "start", "source": ["A", "B"] },
        { "t": 100, "do": "pause", "source": "A", "ms": 3000 },
        { "t": 200, "do": "terminateResume", "source": "A", "gap": 500 },
        { "t": 300, "do": "sequence", "source": "A", "fault": "old", "value": 5 },
        { "t": 400, "do": "sequence", "source": "B", "fault": "reset" },
        { "t": 500, "do": "priority", "source": "B", "value": 255 }
      ]
    })"));
    ASSERT_EQ(2u, s.sources.size());
    EXPECT_EQ(250, s.sources[0].priority);
    EXPECT_EQ(QStringLiteral("12345678-1234-1234-1234-123456789abc"), s.sources[0].cid);
    EXPECT_EQ(s.sources[0].cid, s.sources[1].cid) << "same CID, written in two ways";
    ASSERT_EQ(6u, s.steps.size());
    EXPECT_EQ(ScenarioStep::Type::Pause, s.steps[1].type);
    EXPECT_EQ(3000, s.steps[1].value);
    EXPECT_EQ(ScenarioStep::Type::TerminateResume, s.steps[2].type);
    EXPECT_EQ(500, s.steps[2].value);
    EXPECT_EQ(ScenarioStep::Type::Sequence, s.steps[3].type);
    EXPECT_EQ(static_cast<int>(CStreamServer::SequenceFault::Old), s.steps[3].sequenceFault);
    EXPECT_EQ(5, s.steps[3].value);
    EXPECT_EQ(static_cast<int>(CStreamServer::SequenceFault::Reset), s.steps[4].sequenceFault);
    EXPECT_EQ(1, s.steps[4].value);
    EXPECT_EQ(255, s.steps[5].value);

    Scenario again;
    QString error;
    ASSERT_TRUE(Scenario::fromJson(s.toJson(), again, error)) << error.toStdString();
    EXPECT_EQ(s.toJson(), again.toJson());

    const QString source = QStringLiteral(R"("sources": { "A": { "universe": 1 } })");
    auto withSteps = [&](const QString & steps) { return QStringLiteral("{ %1, \"steps\": [ %2 ] }").arg(source, steps); };
    EXPECT_TRUE(parseError(withSteps(R"({ "t": 0, "do": "pause", "source": "A" })")).contains(QStringLiteral("\"ms\" is missing")));
    EXPECT_TRUE(parseError(withSteps(R"({ "t": 0, "do": "terminateResume", "source": "A", "gap": -1 })")).contains(QStringLiteral("gap")));
    EXPECT_TRUE(parseError(withSteps(R"({ "t": 0, "do": "sequence", "source": "A", "fault": "late" })")).contains(QStringLiteral("drop, jump")));
    EXPECT_TRUE(parseError(withSteps(R"({ "t": 0, "do": "sequence", "source": "A" })")).contains(QStringLiteral("drop, jump")));
    EXPECT_TRUE(parseError(QStringLiteral(R"({ "sources": { "A": { "universe": 1, "cid": "not a cid" } } })")).contains(QStringLiteral("UUID")));
    EXPECT_TRUE(parseError(QStringLiteral(R"({ "sources": { "A": { "universe": 1, "priority": 256 } } })")).contains(QStringLiteral("priority")));
}

// Acceptance criterion of R5: the winning source disappears. A pause longer than the timeout:
// the other source wins after 2.5 s, and the paused one wins again once it is back (as a new
// source, after the 0xDD wait of the receiver); Stream_Terminated then resume: the other source
// wins at once, the first one again after the gap
TEST(ScenarioRun, WinningSourcePausedAndTerminated)
{
    const Scenario scenario = parse(QStringLiteral(R"({
      "sources": {
        "A": { "universe": 4330, "priority": 120 },
        "B": { "universe": 4330, "priority": 100 }
      },
      "steps": [
        { "t": 0,     "do": "start", "source": ["A", "B"] },
        { "t": 1800,  "do": "levels", "source": "A", "range": [1, 4], "value": 10 },
        { "t": 1800,  "do": "levels", "source": "B", "range": [1, 4], "value": 50 },
        { "t": 2100,  "expect": { "universe": 4330, "range": [1, 4], "value": 10, "source": "A" } },
        { "t": 2200,  "do": "pause", "source": "A", "ms": 4000 },
        { "t": 3000,  "expect": { "universe": 4330, "range": [1, 4], "value": 10, "source": "A" } },
        { "t": 5300,  "expect": { "universe": 4330, "range": [1, 4], "value": 50, "source": "B" } },
        { "t": 8200,  "expect": { "universe": 4330, "range": [1, 4], "value": 10, "source": "A" } },
        { "t": 8300,  "do": "terminateResume", "source": "A", "gap": 2000 },
        { "t": 8600,  "expect": { "universe": 4330, "range": [1, 4], "value": 50, "source": "B" } },
        { "t": 12400, "expect": { "universe": 4330, "range": [1, 4], "value": 10, "source": "A" } }
      ]
    })"));
    const RunOutcome o = run(scenario, 1);
    ASSERT_TRUE(o.finished) << "timeout";
    EXPECT_TRUE(o.allPassed);
    printFailures(scenario, o);
}

// -------------------------------------------------------------------------------------------
// Configuration of the Transmit windows saved as a scenario (roadmap R2.4)
// -------------------------------------------------------------------------------------------

TEST(ScenarioFormat, FromConfiguration)
{
    ScenarioSource a;
    a.id = QStringLiteral("T1");
    a.name = QStringLiteral("Desk");
    a.universe = 7;
    a.priority = 120;
    a.priorityMode = PriorityMode::PER_ADDRESS;
    a.pap.fill(120);
    std::fill(a.pap.begin(), a.pap.begin() + 10, quint8(200));
    a.sync = 7001;
    a.forceSync = true;
    a.unicast = QHostAddress(QStringLiteral("192.168.1.50"));
    ScenarioSource b;
    b.id = QStringLiteral("T2");
    b.universe = 7;
    b.slotCount = 20;

    std::array<quint8, MAX_DMX_ADDRESS> la = {};
    std::fill(la.begin(), la.begin() + 4, quint8(255)); // 1-4 = 255
    la[9] = 10; // 10 = 10
    std::array<quint8, MAX_DMX_ADDRESS> lb = {};
    lb.fill(80); // only 1-20 (slot count)

    const Scenario s = Scenario::fromConfiguration({a, b}, {la, lb}, 10000);
    ASSERT_EQ(5u, s.steps.size());
    EXPECT_EQ(ScenarioStep::Type::Start, s.steps[0].type);
    EXPECT_EQ((QStringList{QStringLiteral("T1"), QStringLiteral("T2")}), s.steps[0].sources);
    EXPECT_EQ(ScenarioStep::Type::Levels, s.steps[1].type);
    EXPECT_EQ(1, s.steps[1].first);
    EXPECT_EQ(4, s.steps[1].last);
    EXPECT_EQ(255, s.steps[1].value);
    EXPECT_EQ(10, s.steps[2].first);
    EXPECT_EQ(10, s.steps[2].last);
    EXPECT_EQ(10, s.steps[2].value);
    EXPECT_EQ(QStringList{QStringLiteral("T2")}, s.steps[3].sources);
    EXPECT_EQ(1, s.steps[3].first);
    EXPECT_EQ(20, s.steps[3].last) << "levels beyond the slot count are not saved";
    EXPECT_EQ(ScenarioStep::Type::Stop, s.steps[4].type);
    EXPECT_EQ(10000, s.steps[4].t);
    EXPECT_TRUE(s.steps[4].terminate);

    // The file is a valid scenario with the same content
    Scenario again;
    QString error;
    ASSERT_TRUE(Scenario::fromJson(s.toJson(), again, error)) << error.toStdString();
    EXPECT_EQ(s.toJson(), again.toJson());
    ASSERT_EQ(2u, again.sources.size());
    const ScenarioSource & ra = again.sources[0];
    EXPECT_EQ(QStringLiteral("Desk"), ra.name);
    EXPECT_EQ(120, ra.priority);
    EXPECT_EQ(PriorityMode::PER_ADDRESS, ra.priorityMode);
    EXPECT_EQ(200, ra.pap[0]);
    EXPECT_EQ(120, ra.pap[10]);
    EXPECT_EQ(7001, ra.sync);
    EXPECT_TRUE(ra.forceSync);
    EXPECT_EQ(QHostAddress(QStringLiteral("192.168.1.50")), ra.unicast);
    EXPECT_EQ(20, again.sources[1].slotCount);
}

// The saved configuration runs: both sources reach the reference receiver with their levels
TEST(ScenarioRun, FromConfigurationRuns)
{
    ScenarioSource a;
    a.id = QStringLiteral("T1");
    a.universe = 4340;
    a.priority = 120;
    a.pap.fill(120);
    ScenarioSource b;
    b.id = QStringLiteral("T2");
    b.universe = 4341;
    b.pap.fill(100);
    std::array<quint8, MAX_DMX_ADDRESS> la = {};
    std::fill(la.begin(), la.begin() + 4, quint8(33));
    std::array<quint8, MAX_DMX_ADDRESS> lb = {};
    std::fill(lb.begin(), lb.begin() + 4, quint8(66));

    Scenario s = Scenario::fromConfiguration({a, b}, {la, lb}, 2500);
    ScenarioStep e;
    e.t = 2400;
    e.type = ScenarioStep::Type::Expect;
    e.universe = 4340;
    e.first = 1;
    e.last = 4;
    e.value = 33;
    e.winner = QStringLiteral("T1");
    s.steps.insert(s.steps.end() - 1, e);
    e.universe = 4341;
    e.value = 66;
    e.winner = QStringLiteral("T2");
    s.steps.insert(s.steps.end() - 1, e);

    // Through the file, as the Scenario window does
    Scenario scenario;
    QString error;
    ASSERT_TRUE(Scenario::fromJson(s.toJson(), scenario, error)) << error.toStdString();
    const RunOutcome o = run(scenario, 1);
    ASSERT_TRUE(o.finished) << "timeout";
    EXPECT_TRUE(o.allPassed);
    printFailures(scenario, o);
}

// -------------------------------------------------------------------------------------------
// Receiver test suite (roadmap R2.5, docs/test-ricevitore.md)
// -------------------------------------------------------------------------------------------

TEST(ScenarioFormat, CheckNoteCategoryRequires)
{
    const Scenario s = parse(QStringLiteral(R"({
      "name": "T",
      "category": "Merge",
      "requires": ["ltp", "pap", "ltp"],
      "sources": { "A": { "universe": 1 } },
      "steps": [
        { "t": 0,   "do": "start", "source": "A" },
        { "t": 100, "note": "Watch universe {u1}" },
        { "t": 200, "check": "  Universe {u1}, sync {u3}: is it 50?  " }
      ]
    })"));
    EXPECT_EQ(QStringLiteral("Merge"), s.category);
    EXPECT_EQ((QStringList{QStringLiteral("ltp"), QStringLiteral("pap")}), s.requirements);
    ASSERT_EQ(3u, s.steps.size());
    EXPECT_EQ(ScenarioStep::Type::Note, s.steps[1].type);
    EXPECT_EQ(ScenarioStep::Type::Check, s.steps[2].type);
    EXPECT_TRUE(s.steps[2].isOperatorStep());
    EXPECT_FALSE(s.steps[2].isExpect());
    EXPECT_EQ(QStringLiteral("Universe {u1}, sync {u3}: is it 50?"), s.steps[2].text);
    EXPECT_EQ(QStringLiteral("Universe 1, sync 3: is it 50?"), s.text(s.steps[2]));
    EXPECT_TRUE(s.expectedUniverses().isEmpty());

    Scenario again;
    QString error;
    ASSERT_TRUE(Scenario::fromJson(s.toJson(), again, error)) << error.toStdString();
    EXPECT_EQ(s.toJson(), again.toJson());

    const QString source = QStringLiteral(R"("sources": { "A": { "universe": 1 } })");
    auto withSteps = [&](const QString & steps) { return QStringLiteral("{ %1, \"steps\": [ %2 ] }").arg(source, steps); };
    EXPECT_TRUE(parseError(withSteps(R"({ "t": 0, "check": "" })")).contains(QStringLiteral("non-empty")));
    EXPECT_TRUE(parseError(withSteps(R"({ "t": 0, "check": 5 })")).contains(QStringLiteral("must be a string")));
    EXPECT_TRUE(parseError(withSteps(R"({ "t": 0, "check": "a", "do": "start", "source": "A" })")).contains(QStringLiteral("only one of")));
    EXPECT_TRUE(parseError(withSteps(R"({ "t": 0, "note": "a", "value": 1 })")).contains(QStringLiteral("unknown key")));
    EXPECT_TRUE(parseError(QStringLiteral(R"({ "requires": ["dmx"], %1 })").arg(source)).contains(QStringLiteral("unknown function")));
    EXPECT_TRUE(parseError(QStringLiteral(R"({ "requires": "ltp", %1 })").arg(source)).contains(QStringLiteral("must be a list")));
}

TEST(ScenarioFormat, Retarget)
{
    Scenario s = parse(QStringLiteral(R"({
      "sources": {
        "A": { "universe": 1, "sync": 3 },
        "B": { "universe": 2, "unicast": "10.0.0.9" }
      },
      "steps": [
        { "t": 0,   "do": "start", "source": ["A", "B"] },
        { "t": 100, "do": "sync", "source": "B", "address": 0 },
        { "t": 100, "do": "sync", "source": "A", "address": 4 },
        { "t": 200, "do": "syncFault", "address": 3, "suspended": true },
        { "t": 200, "do": "syncSkip", "address": 3, "value": 2 },
        { "t": 300, "do": "syncMaster", "address": 4, "rate": 10 },
        { "t": 400, "expect": { "universe": 2, "value": 0 } },
        { "t": 500, "check": "U{u1} and U{u2}, sync {u3}, {x}" }
      ]
    })"));
    const QHostAddress dut(QStringLiteral("192.168.1.50"));
    QString error;
    ASSERT_TRUE(s.retarget(101, dut, error)) << error.toStdString();
    EXPECT_EQ(101, s.sources[0].universe);
    EXPECT_EQ(103, s.sources[0].sync);
    EXPECT_EQ(102, s.sources[1].universe);
    EXPECT_EQ(0, s.sources[1].sync);
    EXPECT_EQ(dut, s.sources[0].unicast);
    EXPECT_EQ(dut, s.sources[1].unicast);
    EXPECT_EQ(0, s.steps[1].syncAddress) << "sync address 0 (none) stays 0";
    EXPECT_EQ(104, s.steps[2].syncAddress);
    EXPECT_EQ(103, s.steps[3].syncAddress);
    EXPECT_EQ(103, s.steps[4].syncAddress);
    EXPECT_EQ(104, s.steps[5].syncAddress);
    EXPECT_EQ(dut, s.steps[5].destination);
    EXPECT_EQ(102, s.steps[6].universe);
    EXPECT_EQ(QStringLiteral("U101 and U102, sync 103, {x}"), s.text(s.steps[7]));
    EXPECT_EQ((QList<quint16>{102}), s.expectedUniverses());

    // Multicast: the unicast addresses are cleared
    ASSERT_TRUE(s.retarget(1, QHostAddress(), error));
    EXPECT_TRUE(s.sources[1].unicast.isNull());
    EXPECT_TRUE(s.steps[5].destination.isNull());
    EXPECT_EQ(101, s.sources[0].universe);
    EXPECT_EQ(QStringLiteral("U101 and U102, sync 103, {x}"), s.text(s.steps[7]));

    // Out of range: refused, scenario unchanged
    const QByteArray before = s.toJson();
    EXPECT_FALSE(s.retarget(63900, dut, error));
    EXPECT_TRUE(error.contains(QStringLiteral("outside"))) << error.toStdString();
    EXPECT_EQ(before, s.toJson());
}

namespace
{
    // A source on universe %1 with a check at 2000 ms and an expect after it
    QString checkScenario(int universe)
    {
        return QStringLiteral(R"({
          "sources": { "A": { "universe": %1 } },
          "steps": [
            { "t": 0,    "do": "start", "source": "A" },
            { "t": 1800, "do": "levels", "source": "A", "range": [1, 4], "value": 70 },
            { "t": 2000, "check": "Universe {u%1}: 70?" },
            { "t": 2300, "expect": { "universe": %1, "range": [1, 4], "value": 70, "source": "A" } },
            { "t": 2400, "do": "stop", "source": "A" }
          ]
        })")
            .arg(universe);
    }
} // namespace

// A check stops the timeline until the answer: the sources keep sending, the next steps keep their
// distance from the check, the answer and the note go into the results
TEST(ScenarioRun, CheckPausesTimeline)
{
    const Scenario scenario = parse(checkScenario(4350));
    QElapsedTimer wait;
    QString question;
    const RunOutcome o = run(
        scenario,
        1,
        -1,
        [&](ScenarioRunner & runner) {
            runner.setManualChecks(true);
            QObject::connect(&runner, &ScenarioRunner::checkRequested, &runner, [&](int run, int index, const QString & q) {
                EXPECT_EQ(1, run);
                EXPECT_EQ(2, index);
                question = q;
                wait.start();
                QTimer::singleShot(1500, &runner, [&runner]() { runner.answerCheck(ScenarioRunner::Failed, QStringLiteral("dim")); });
            });
        },
        1500);
    ASSERT_TRUE(o.finished) << "timeout";
    EXPECT_EQ(QStringLiteral("Universe 4350: 70?"), question);
    EXPECT_FALSE(o.allPassed) << "the check failed";
    EXPECT_GE(wait.elapsed(), 1500);

    const ScenarioStepResult * check = nullptr;
    const ScenarioStepResult * expect = nullptr;
    for (const auto & r : o.results)
    {
        if (r.index == 2) check = &r;
        if (r.index == 3) expect = &r;
    }
    ASSERT_TRUE(check);
    ASSERT_TRUE(expect);
    EXPECT_TRUE(check->check);
    EXPECT_FALSE(check->passed);
    EXPECT_FALSE(check->skipped);
    EXPECT_TRUE(check->detail.contains(QStringLiteral("dim"))) << check->detail.toStdString();
    // The expect runs 300 ms of timeline after the check, not 1.5 s late
    EXPECT_TRUE(expect->passed) << expect->detail.toStdString();
    EXPECT_LT(expect->actual - expect->planned, 200);
    EXPECT_EQ(TestSuite::Outcome::Failed, TestSuite::outcome(o.results, false));
    EXPECT_TRUE(o.csv.contains(QStringLiteral("FAILED")));
}

// Without manual checks (default) a check is skipped at once; without the reference receiver the
// expect steps are skipped and cannot fail
TEST(ScenarioRun, ChecksAndReferenceCanBeSwitchedOff)
{
    const Scenario passing = parse(checkScenario(4351));
    const RunOutcome a = run(passing, 1);
    ASSERT_TRUE(a.finished) << "timeout";
    EXPECT_TRUE(a.allPassed);
    printFailures(passing, a);
    bool sawCheck = false;
    for (const auto & r : a.results)
        if (r.check)
        {
            sawCheck = true;
            EXPECT_TRUE(r.skipped);
        }
    EXPECT_TRUE(sawCheck);
    EXPECT_EQ(TestSuite::Outcome::Passed, TestSuite::outcome(a.results, false));

    // The expect would fail (value 71), but the reference receiver is not used
    Scenario failing = parse(checkScenario(4352).replace(QStringLiteral("\"value\": 70, \"source\""), QStringLiteral("\"value\": 71, \"source\"")));
    const RunOutcome b = run(failing, 1, -1, [](ScenarioRunner & runner) { runner.setReferenceEnabled(false); });
    ASSERT_TRUE(b.finished) << "timeout";
    EXPECT_TRUE(b.allPassed);
    for (const auto & r : b.results)
        if (r.expect) EXPECT_TRUE(r.skipped);
    EXPECT_EQ(TestSuite::Outcome::NotVerified, TestSuite::outcome(b.results, false));
    EXPECT_EQ(TestSuite::Outcome::Stopped, TestSuite::outcome(b.results, true));
}

// The built-in library: every file parses, is in the resources, has a category and checks
TEST(TestSuiteLibrary, FilesAreValid)
{
    QStringList errors;
    const auto tests = TestSuite::load(QStringLiteral(TESTSUITE_DIR), QStringLiteral("Other"), errors);
    EXPECT_TRUE(errors.isEmpty()) << errors.join(QLatin1Char('\n')).toStdString();
    EXPECT_EQ(41u, tests.size());

    // The same files in the built-in library of the app (":/testsuite", res/testsuite.qrc)
    QStringList builtInErrors;
    const auto builtIn = TestSuite::load(TestSuite::kBuiltIn, QStringLiteral("Other"), builtInErrors);
    EXPECT_TRUE(builtInErrors.isEmpty()) << builtInErrors.join(QLatin1Char('\n')).toStdString();
    EXPECT_EQ(tests.size(), builtIn.size()) << "tests in the built-in library";

    QSet<QString> names;
    for (const auto & t : tests)
    {
        const QString name = QFileInfo(t.file).fileName();
        SCOPED_TRACE(name.toStdString());
        EXPECT_TRUE(QFile::exists(TestSuite::kBuiltIn + QLatin1Char('/') + name)) << "missing in res/testsuite.qrc";
        EXPECT_NE(QStringLiteral("Other"), t.scenario.category);
        EXPECT_FALSE(t.scenario.description.isEmpty());
        EXPECT_FALSE(names.contains(t.scenario.name)) << "duplicate name";
        names.insert(t.scenario.name);
        int checks = 0;
        int expects = 0;
        for (const auto & step : t.scenario.steps)
        {
            if (step.type == ScenarioStep::Type::Check) ++checks;
            if (step.isExpect()) ++expects;
        }
        EXPECT_GT(checks, 0);
        EXPECT_GT(expects, 0);
        // Every test of the library stops its sources at the end
        EXPECT_TRUE(t.scenario.steps.back().type == ScenarioStep::Type::Stop || t.scenario.steps.back().type == ScenarioStep::Type::Check);
    }
}

// The expected results of the library hold on the reference receiver, moved to other universes
// as the Receiver Test window does (checks not asked)
TEST(TestSuiteLibrary, ReferenceResultsHold)
{
    QStringList errors;
    const auto tests = TestSuite::load(QStringLiteral(TESTSUITE_DIR), QStringLiteral("Other"), errors);
    ASSERT_FALSE(tests.empty());
    int base = 4400;
    for (const auto & t : tests)
    {
        SCOPED_TRACE(QFileInfo(t.file).fileName().toStdString());
        Scenario scenario = t.scenario;
        QString error;
        ASSERT_TRUE(scenario.retarget(base, QHostAddress(), error)) << error.toStdString();
        base += 10;
        const RunOutcome o = run(scenario, 1);
        ASSERT_TRUE(o.finished) << "timeout";
        EXPECT_TRUE(o.allPassed);
        printFailures(scenario, o);
        EXPECT_EQ(TestSuite::Outcome::Passed, TestSuite::outcome(o.results, false));
    }
}
