// Tests of the receive merge (HTP / LTP) and of Universe Synchronization applied in reception
// (roadmap R1, docs/ricevitore-di-riferimento.md).
//
// The listener is not started: it has no sockets and the tests feed it datagrams built here
// through sACNListener::processDatagram(), in the test thread. Synchronization packets go
// through the same path (sACNSynchronizationRX), and their queued notification is delivered by
// processing the events of the test thread. A listener that is not started stays in its
// initial sampling period, so a new source is accepted with its first packet.

#include "gtest/gtest.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QStringList>

#include <array>
#include <cstring>
#include <memory>
#include <vector>

#include "VHD.h"
#include "defpack.h"
#include "models/mergeresultexport.h"
#include "preferences.h"
#include "sacn/sacnlistener.h"
#include "sacn/sacnsynchronization.h"
#include "sacn/streamcommon.h"

namespace
{
    const QHostAddress kDestination(QStringLiteral("127.0.0.1")); // unicast: no multicast group check
    const QHostAddress kSender(QStringLiteral("127.0.0.1"));

    using Levels = std::array<quint8, MAX_DMX_ADDRESS>;

    Levels flat(quint8 value)
    {
        Levels l;
        l.fill(value);
        return l;
    }

    // Process events (queued synchronization notifications) for ms milliseconds
    void wait(int ms)
    {
        QElapsedTimer t;
        t.start();
        do
        {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        } while (t.elapsed() < ms);
    }

    // A source on the network, as seen by the receiver: builds its data packets
    class TestSource
    {
    public:

        TestSource(sACNListener & listener, const char * name, quint8 priority)
            : m_listener(listener), m_cid(CID::CreateCid()), m_name(name), m_priority(priority)
        {}

        quint16 syncAddress = NOT_SYNCHRONIZED_VALUE;
        bool forceSync = false;
        bool preview = false;

        void send(const Levels & levels) { sendPacket(STARTCODE_DMX, levels, 0); }
        void terminate() { sendPacket(STARTCODE_DMX, m_last, STREAM_TERMINATED_OPTION); }
        void setLevel(int address1, quint8 value)
        {
            Levels l = m_last;
            l[address1 - 1] = value;
            send(l);
        }
        void keepAlive() { send(m_last); }
        void sendPap(const Levels & pap) { sendPacket(STARTCODE_PRIORITY, pap, 0); }
        void setPriority(quint8 priority) { m_priority = priority; }

        const QString name() const { return QString::fromLatin1(m_name); }
        const CID & cid() const { return m_cid; }

    private:

        void sendPacket(quint8 startCode, const Levels & levels, quint8 extraOptions)
        {
            QByteArray buf(STREAM_HEADER_SIZE + MAX_DMX_ADDRESS, '\0');
            auto * p = reinterpret_cast<quint8 *>(buf.data());
            const quint16 sync = syncAddress;
            const quint8 options = extraOptions | (preview ? PREVIEW_DATA_OPTION : 0)
                | ((forceSync && sync != NOT_SYNCHRONIZED_VALUE) ? FORCE_SYCHRONIZATION_OPTION : 0);
            InitStreamHeader(p, m_cid, m_name, m_priority, sync, options, startCode, m_listener.universe(), MAX_DMX_ADDRESS);
            p[SEQ_NUM_ADDR] = ++m_sequence;
            std::memcpy(p + STREAM_HEADER_SIZE, levels.data(), MAX_DMX_ADDRESS);
            if (startCode == STARTCODE_DMX) m_last = levels;
            m_listener.processDatagram(buf, kDestination, kSender);
        }

        sACNListener & m_listener;
        const CID m_cid;
        const char * m_name;
        quint8 m_priority;
        quint8 m_sequence = 0;
        Levels m_last = {};
    };

    // A synchronization source (its own CID, as sACNView's transmitter does)
    class TestSyncSource
    {
    public:

        TestSyncSource(sACNListener & listener, quint16 address)
            : m_listener(listener), m_cid(CID::CreateCid()), m_address(address)
        {}

        // Sends a synchronization packet and delivers the queued notification
        void sync()
        {
            QByteArray buf(E131_UNIVERSE_SYNCHRONIZATION_SIZE_MIN, '\0');
            auto * p = reinterpret_cast<quint8 *>(buf.data());
            PackBUint16(p + PREAMBLE_SIZE_ADDR, RLP_PREAMBLE_SIZE);
            PackBUint16(p + POSTAMBLE_SIZE_ADDR, RLP_POSTAMBLE_SIZE);
            std::memcpy(p + ACN_IDENTIFIER_ADDR, ACN_IDENTIFIER, ACN_IDENTIFIER_SIZE);
            VHD_PackFlags(p + ROOT_FLAGS_AND_LENGTH_ADDR, false, false, false);
            VHD_PackLength(p + ROOT_FLAGS_AND_LENGTH_ADDR, buf.size() - ROOT_FLAGS_AND_LENGTH_ADDR, false);
            PackBUint32(p + ROOT_VECTOR_ADDR, VECTOR_ROOT_E131_EXTENDED);
            m_cid.Pack(p + CID_ADDR);
            VHD_PackFlags(p + SYNC_FLAGS_AND_LENGTH_ADDR, false, false, false);
            VHD_PackLength(p + SYNC_FLAGS_AND_LENGTH_ADDR, buf.size() - SYNC_FLAGS_AND_LENGTH_ADDR, false);
            PackBUint32(p + SYNC_VECTOR_ADDR, VECTOR_E131_EXTENDED_SYNCHRONIZATION);
            PackBUint8(p + SYNC_SEQ_NUM_ADDR, ++m_sequence);
            PackBUint16(p + SYNC_SYNCHRONIZATION_ADDRESS, m_address);
            m_listener.processDatagram(buf, kDestination, kSender);
            wait(20);
        }

    private:

        sACNListener & m_listener;
        const CID m_cid;
        const quint16 m_address;
        quint8 m_sequence = 0;
    };

} // namespace

// -------------------------------------------------------------------------------------------
// Fixture
// -------------------------------------------------------------------------------------------

class ReceiverMerge : public ::testing::Test
{
protected:

    void SetUp() override
    {
        Preferences::Instance().SetRxMergeMode(Preferences::RxMergeMode::HTP);
        Preferences::Instance().SetRxApplySync(false);
        Preferences::Instance().SetETCDD(true);
        Preferences::Instance().SetMergeIllegalPriorities(false);
        Preferences::Instance().SetBlindVisualizer(true); // preview sources shown, never merged
        m_listener = std::make_unique<sACNListener>(s_nextUniverse++);
    }

    void TearDown() override
    {
        m_listener.reset();
        Preferences::Instance().SetRxMergeMode(Preferences::RxMergeMode::HTP);
        Preferences::Instance().SetRxApplySync(false);
    }

    sACNListener & listener() { return *m_listener; }

    // Merged level of an address (1-512), -1 if no source
    int level(int address1) { return m_listener->mergedLevelsOnly()[address1 - 1]; }

    QString winner(int address1)
    {
        const auto merged = m_listener->mergedLevel(address1 - 1);
        return merged.winningSource ? merged.winningSource->name : QString();
    }

    const sACNSource * source(const TestSource & s) const
    {
        for (const sACNSource * ps : m_listener->getSourceList())
            if (ps->src_cid == s.cid()) return ps;
        return nullptr;
    }

    // Re-merge every address now (as the background merge timer of a started listener does)
    void fullMerge()
    {
        m_listener->doFullMerge();
        QMetaObject::invokeMethod(m_listener.get(), "performMerge", Qt::DirectConnection);
    }

    void checkSyncLoss() { QMetaObject::invokeMethod(m_listener.get(), "checkSyncLoss", Qt::DirectConnection); }
    void checkSourceExpiration() { QMetaObject::invokeMethod(m_listener.get(), "checkSourceExpiration", Qt::DirectConnection); }

    std::unique_ptr<sACNListener> m_listener;
    static inline quint16 s_nextUniverse = 4101;
};

class ReceiverSync : public ReceiverMerge
{
protected:

    void SetUp() override
    {
        ReceiverMerge::SetUp();
        Preferences::Instance().SetRxApplySync(true);
    }
};

// -------------------------------------------------------------------------------------------
// HTP / LTP
// -------------------------------------------------------------------------------------------

// Reference behaviour, unchanged: highest level among the sources at the highest priority
TEST_F(ReceiverMerge, HtpHighestLevelWins)
{
    TestSource a(listener(), "A", 100), b(listener(), "B", 100);
    a.send(flat(200));
    b.send(flat(50));
    EXPECT_EQ(200, level(1));
    EXPECT_EQ(QStringLiteral("A"), winner(1));
    a.setLevel(1, 10);
    EXPECT_EQ(50, level(1));
}

// LTP: the latest change wins, a packet repeating the same values is not a change
TEST_F(ReceiverMerge, LtpLatestChangeWins)
{
    Preferences::Instance().SetRxMergeMode(Preferences::RxMergeMode::LTP);
    TestSource a(listener(), "A", 100), b(listener(), "B", 100);
    a.send(flat(200));
    b.send(flat(50));
    EXPECT_EQ(50, level(1)) << "B arrived last";

    a.setLevel(1, 100);
    EXPECT_EQ(100, level(1));
    EXPECT_EQ(QStringLiteral("A"), winner(1));

    b.keepAlive(); // same values: not a change
    a.keepAlive();
    b.keepAlive();
    EXPECT_EQ(100, level(1));
    EXPECT_EQ(50, level(2)) << "address 2 not changed by A";

    b.setLevel(1, 0); // lower level, latest change
    EXPECT_EQ(0, level(1));
    EXPECT_EQ(QStringLiteral("B"), winner(1));
}

// LTP: a new source counts as the latest change on every address it sends
TEST_F(ReceiverMerge, LtpNewSourceIsLatest)
{
    Preferences::Instance().SetRxMergeMode(Preferences::RxMergeMode::LTP);
    TestSource a(listener(), "A", 100);
    a.send(flat(200));
    a.setLevel(1, 255);

    TestSource b(listener(), "B", 100);
    Levels l = flat(0);
    l[1] = 30;
    b.send(l);
    EXPECT_EQ(0, level(1));
    EXPECT_EQ(30, level(2));
    EXPECT_EQ(0, level(512));
    EXPECT_EQ(QStringLiteral("B"), winner(512));
}

// LTP applies only between sources at the same priority
TEST_F(ReceiverMerge, LtpHigherPriorityStillWins)
{
    Preferences::Instance().SetRxMergeMode(Preferences::RxMergeMode::LTP);
    TestSource a(listener(), "A", 100), b(listener(), "B", 50);
    a.send(flat(200));
    b.send(flat(10)); // new, but lower priority
    EXPECT_EQ(200, level(1));
    b.setLevel(1, 20);
    EXPECT_EQ(200, level(1));
    EXPECT_EQ(QStringLiteral("A"), winner(1));
}

// LTP is evaluated on every address separately
TEST_F(ReceiverMerge, LtpPerAddress)
{
    Preferences::Instance().SetRxMergeMode(Preferences::RxMergeMode::LTP);
    TestSource a(listener(), "A", 100), b(listener(), "B", 100);
    a.send(flat(100));
    b.send(flat(50));
    a.setLevel(1, 111);
    b.setLevel(2, 222);
    EXPECT_EQ(111, level(1));
    EXPECT_EQ(222, level(2));
    EXPECT_EQ(50, level(3)) << "B is the latest (new) source on address 3";
}

// Winner lost: highest priority first, then the latest change among those sources
TEST_F(ReceiverMerge, LtpWinnerLostFallsBackToLatestChangeAtHighestPriority)
{
    Preferences::Instance().SetRxMergeMode(Preferences::RxMergeMode::LTP);
    TestSource d(listener(), "D", 100), c(listener(), "C", 50), b(listener(), "B", 100), a(listener(), "A", 100);
    d.send(flat(10));
    c.send(flat(20));
    b.send(flat(30));
    a.send(flat(40));
    d.setLevel(1, 11);
    b.setLevel(1, 33); // latest change at priority 100, after A
    a.setLevel(1, 44); // latest change overall at priority 100
    c.setLevel(1, 22); // latest change overall, lower priority
    EXPECT_EQ(44, level(1));

    a.terminate(); // no hold last look: A leaves the merge at once
    EXPECT_EQ(33, level(1)) << "expected B: latest change among the priority-100 sources";
    EXPECT_EQ(QStringLiteral("B"), winner(1));
    EXPECT_EQ(30, level(2)) << "address 2: B is newer than D";
}

// Changing the mode re-merges every address at the next merge
TEST_F(ReceiverMerge, ModeChangeRemerges)
{
    TestSource a(listener(), "A", 100), b(listener(), "B", 100);
    a.send(flat(200));
    b.send(flat(50));
    EXPECT_EQ(200, level(1));
    Preferences::Instance().SetRxMergeMode(Preferences::RxMergeMode::LTP);
    a.keepAlive(); // no change of levels: the merge runs because of the mode change
    EXPECT_EQ(50, level(1));
    Preferences::Instance().SetRxMergeMode(Preferences::RxMergeMode::HTP);
    b.keepAlive();
    EXPECT_EQ(200, level(1));
}

// CSV export of the merge result
TEST_F(ReceiverMerge, MergeResultCsv)
{
    TestSource a(listener(), "A \"main\"", 100), b(listener(), "B", 100);
    Levels la = flat(0);
    la[0] = 200;
    a.send(la);
    b.send(flat(50));

    const QString csv = MergeResultToCsv(listener().mergedLevels(), QStringLiteral("HTP"), false);
    const QStringList lines = csv.split(QStringLiteral("\r\n"), Qt::SkipEmptyParts);
    ASSERT_EQ(MAX_DMX_ADDRESS + 1, lines.size());
    EXPECT_EQ(
        QStringLiteral("Address,Level,Priority,Winning source,Winning CID,Other sources,Merge mode,Sync in reception"),
        lines[0]);
    EXPECT_EQ(
        QStringLiteral("1,200,100,\"A \"\"main\"\"\",%1,\"B\",\"HTP\",Off").arg(CID::CIDIntoQString(a.cid())),
        lines[1]);
    EXPECT_EQ(
        QStringLiteral("2,50,100,\"B\",%1,\"A \"\"main\"\"\",\"HTP\",Off").arg(CID::CIDIntoQString(b.cid())),
        lines[2]);
}

// -------------------------------------------------------------------------------------------
// Universe Synchronization in reception
// -------------------------------------------------------------------------------------------

// Before its first synchronization packet a source is not synchronized: levels on arrival
TEST_F(ReceiverSync, NotSynchronizedBeforeFirstSyncPacket)
{
    TestSource a(listener(), "A", 100);
    a.syncAddress = 7001;
    a.send(flat(10));
    EXPECT_EQ(10, level(1));
    a.send(flat(20));
    EXPECT_EQ(20, level(1));
    ASSERT_NE(nullptr, source(a));
    EXPECT_EQ(sACNSource::SyncState::NotSynchronized, source(a)->sync_state);
}

// After a synchronization packet levels are held until the next one
TEST_F(ReceiverSync, LevelsHeldUntilSyncPacket)
{
    TestSource a(listener(), "A", 100);
    TestSyncSource sync(listener(), 7002);
    a.syncAddress = 7002;
    a.send(flat(10));
    sync.sync();
    EXPECT_EQ(sACNSource::SyncState::Synchronized, source(a)->sync_state);

    a.send(flat(20));
    EXPECT_EQ(10, level(1)) << "applied before the synchronization packet";
    a.send(flat(30)); // only the latest held packet counts
    EXPECT_EQ(10, level(1));
    sync.sync();
    EXPECT_EQ(30, level(1));
    sync.sync(); // nothing new
    EXPECT_EQ(30, level(1));
}

// Every source of the synchronization address is applied by the same packet
TEST_F(ReceiverSync, SourcesAppliedTogether)
{
    TestSource a(listener(), "A", 100), b(listener(), "B", 100);
    TestSyncSource sync(listener(), 7003);
    a.syncAddress = b.syncAddress = 7003;
    a.send(flat(0));
    b.send(flat(0));
    sync.sync();

    a.setLevel(1, 100);
    b.setLevel(2, 200);
    EXPECT_EQ(0, level(1));
    EXPECT_EQ(0, level(2));
    sync.sync();
    EXPECT_EQ(100, level(1));
    EXPECT_EQ(200, level(2));
}

// Synchronization lost with Force_Synchronization 0: the source keeps holding until it resumes
TEST_F(ReceiverSync, SyncLostForceSyncOffKeepsHolding)
{
    TestSource a(listener(), "A", 100);
    TestSyncSource sync(listener(), 7004);
    a.syncAddress = 7004;
    a.send(flat(10));
    sync.sync();

    a.send(flat(20));
    for (int i = 0; i < 6; ++i)
    {
        wait(500);
        a.send(flat(static_cast<quint8>(21 + i)));
    }
    EXPECT_EQ(10, level(1)) << "levels applied without synchronization";
    EXPECT_EQ(sACNSource::SyncState::Holding, source(a)->sync_state);
    checkSyncLoss();
    EXPECT_EQ(sACNSource::SyncState::Holding, source(a)->sync_state);

    sync.sync(); // resumes: the latest held levels
    EXPECT_EQ(26, level(1));
    EXPECT_EQ(sACNSource::SyncState::Synchronized, source(a)->sync_state);
}

// Synchronization lost with Force_Synchronization 1: back to levels on arrival, held levels
// discarded
TEST_F(ReceiverSync, SyncLostForceSyncOnRevertsAndDiscardsHeld)
{
    TestSource a(listener(), "A", 100);
    TestSyncSource sync(listener(), 7005);
    a.syncAddress = 7005;
    a.forceSync = true;
    a.send(flat(10));
    sync.sync();
    a.send(flat(20)); // held
    EXPECT_EQ(10, level(1));

    wait(2700); // no synchronization packet for more than 2.5 s
    a.send(flat(30));
    EXPECT_EQ(30, level(1));
    EXPECT_EQ(sACNSource::SyncState::NotSynchronized, source(a)->sync_state);
    EXPECT_EQ(1u, source(a)->sync_discarded) << "the held levels (20) must be discarded";

    sync.sync(); // resumes: synchronized again, nothing held
    EXPECT_EQ(30, level(1));
    EXPECT_EQ(sACNSource::SyncState::Synchronized, source(a)->sync_state);
    a.send(flat(40));
    EXPECT_EQ(30, level(1));
    sync.sync();
    EXPECT_EQ(40, level(1));
}

// Force_Synchronization 1: the loss is also detected without new data, and the held levels are
// discarded (not applied by a later synchronization packet)
TEST_F(ReceiverSync, SyncLossCheckDiscardsHeldLevels)
{
    TestSource a(listener(), "A", 100);
    TestSyncSource sync(listener(), 7006);
    a.syncAddress = 7006;
    a.forceSync = true;
    a.send(flat(10));
    sync.sync();
    a.send(flat(20)); // held

    wait(2700);
    checkSyncLoss();
    EXPECT_EQ(sACNSource::SyncState::NotSynchronized, source(a)->sync_state);
    sync.sync();
    EXPECT_EQ(10, level(1)) << "discarded levels applied";
}

// A source that stops sending the synchronization address leaves sync mode at once
TEST_F(ReceiverSync, SourceStopsSynchronizing)
{
    TestSource a(listener(), "A", 100);
    TestSyncSource sync(listener(), 7007);
    a.syncAddress = 7007;
    a.send(flat(10));
    sync.sync();
    a.send(flat(20)); // held

    a.syncAddress = NOT_SYNCHRONIZED_VALUE;
    a.send(flat(30));
    EXPECT_EQ(30, level(1));
    EXPECT_EQ(1u, source(a)->sync_discarded);
    EXPECT_EQ(sACNSource::SyncState::NotSynchronized, source(a)->sync_state);
}

// A new synchronization address: not synchronized until a packet arrives for it
TEST_F(ReceiverSync, SyncAddressChange)
{
    TestSource a(listener(), "A", 100);
    TestSyncSource syncOld(listener(), 7008), syncNew(listener(), 7009);
    a.syncAddress = 7008;
    a.send(flat(10));
    syncOld.sync();
    a.send(flat(20)); // held

    a.syncAddress = 7009;
    a.send(flat(30));
    EXPECT_EQ(30, level(1));
    EXPECT_EQ(sACNSource::SyncState::NotSynchronized, source(a)->sync_state);
    syncOld.sync();
    EXPECT_EQ(sACNSource::SyncState::NotSynchronized, source(a)->sync_state) << "synchronized by the old address";
    syncNew.sync();
    EXPECT_EQ(sACNSource::SyncState::Synchronized, source(a)->sync_state);
    a.send(flat(40));
    EXPECT_EQ(30, level(1));
}

// With the preference off synchronization packets are ignored (previous behaviour)
TEST_F(ReceiverSync, PreferenceOffIgnoresSync)
{
    Preferences::Instance().SetRxApplySync(false);
    TestSource a(listener(), "A", 100);
    TestSyncSource sync(listener(), 7010);
    a.syncAddress = 7010;
    a.send(flat(10));
    sync.sync();
    a.send(flat(20));
    EXPECT_EQ(20, level(1));
    EXPECT_EQ(sACNSource::SyncState::NotSynchronized, source(a)->sync_state);
}

// LTP with synchronization: the order of arrival of the held packets decides
TEST_F(ReceiverSync, LtpUsesArrivalOrderOfHeldPackets)
{
    Preferences::Instance().SetRxMergeMode(Preferences::RxMergeMode::LTP);
    TestSource a(listener(), "A", 100), b(listener(), "B", 100);
    TestSyncSource sync(listener(), 7011);
    a.syncAddress = b.syncAddress = 7011;
    a.send(flat(0));
    b.send(flat(0));
    sync.sync();

    b.setLevel(1, 50);
    a.setLevel(1, 100); // arrives last
    sync.sync();
    EXPECT_EQ(100, level(1));
    EXPECT_EQ(QStringLiteral("A"), winner(1));

    a.setLevel(1, 101);
    b.setLevel(1, 51); // arrives last
    sync.sync();
    EXPECT_EQ(51, level(1));
}

// -------------------------------------------------------------------------------------------
// Sources: preview data and source loss (docs/scelte-implementative.md, S1, S2, S5)
// -------------------------------------------------------------------------------------------

// Preview data is shown in the source list but never merged
TEST_F(ReceiverMerge, PreviewDataNotMerged)
{
    TestSource a(listener(), "A", 100), b(listener(), "B", 100);
    b.preview = true;
    a.send(flat(10));
    b.send(flat(200));
    EXPECT_EQ(10, level(1));
    EXPECT_EQ(QStringLiteral("A"), winner(1));
    ASSERT_NE(nullptr, source(b));
    EXPECT_TRUE(source(b)->isPreview);
    EXPECT_TRUE(listener().mergedLevel(0).otherSources.isEmpty()) << "preview source listed in the merge";

    b.preview = false; // live output from now on
    b.keepAlive();
    EXPECT_EQ(200, level(1));
    EXPECT_EQ(QStringLiteral("B"), winner(1));

    b.preview = true; // back to preview: out of the merge at once
    b.keepAlive();
    EXPECT_EQ(10, level(1));
}

// LTP: a source leaving preview is a new source, so its levels are the latest change
TEST_F(ReceiverMerge, LtpSourceLeavingPreviewIsNew)
{
    Preferences::Instance().SetRxMergeMode(Preferences::RxMergeMode::LTP);
    TestSource a(listener(), "A", 100), b(listener(), "B", 100);
    b.preview = true;
    b.send(flat(5));
    a.send(flat(10));
    a.setLevel(1, 11);
    EXPECT_EQ(11, level(1));

    b.preview = false;
    b.keepAlive(); // same levels as in preview: still the latest change
    EXPECT_EQ(5, level(1));
    EXPECT_EQ(5, level(512));
    EXPECT_EQ(QStringLiteral("B"), winner(1));
}

// No hold last look: a terminated source leaves the merge with its Stream_Terminated packet
TEST_F(ReceiverMerge, TerminatedSourceLeavesAtOnce)
{
    TestSource a(listener(), "A", 100), b(listener(), "B", 100);
    a.send(flat(10));
    b.send(flat(50));
    EXPECT_EQ(50, level(1));

    b.terminate();
    EXPECT_EQ(10, level(1));
    EXPECT_EQ(QStringLiteral("A"), winner(1));
}

// A source that sends Stream_Terminated and comes back with the same CID is a new source: in LTP it
// is the latest change, even with the levels it had (it was revived as the same source before the
// background check, 500 ms)
TEST_F(ReceiverMerge, LtpTerminatedSourceReturnsAsNew)
{
    Preferences::Instance().SetRxMergeMode(Preferences::RxMergeMode::LTP);
    TestSource a(listener(), "A", 100), b(listener(), "B", 100);
    a.send(flat(10));
    b.send(flat(50));
    EXPECT_EQ(50, level(1)) << "B is the latest change";

    a.terminate();
    a.terminate(); // the 2nd and 3rd Stream_Terminated do not revive it
    EXPECT_FALSE(source(a)->src_valid);
    EXPECT_EQ(50, level(1));

    a.sendPap(flat(100)); // a 0xDD after the termination does not revive it
    fullMerge();
    EXPECT_FALSE(source(a)->src_valid) << "revived by a 0xDD packet";
    EXPECT_EQ(50, level(1));

    a.keepAlive(); // back with the same levels: waits for its 0xDD (1.5 s) as a new source
    wait(1600);
    a.keepAlive();
    fullMerge();
    EXPECT_TRUE(source(a)->src_valid);
    EXPECT_EQ(10, level(1)) << "A came back: it is the latest change";
    EXPECT_EQ(QStringLiteral("A"), winner(1));
}

// A source that comes back waits for its 0xDD (1.5 s): until its first accepted 0x00 packet it stays
// out of the merge, and the levels of its previous transmission do not come back
TEST_F(ReceiverMerge, ReturningSourceDoesNotBringBackOldLevels)
{
    TestSource a(listener(), "A", 100), b(listener(), "B", 100);
    a.send(flat(255));
    b.send(flat(10));
    EXPECT_EQ(255, level(1));

    a.terminate();
    EXPECT_EQ(10, level(1));

    a.send(flat(0)); // back, not accepted yet
    EXPECT_TRUE(source(a)->src_valid);
    b.setLevel(1, 20); // merges address 1 again
    EXPECT_EQ(20, level(1)) << "old level of A";
    EXPECT_EQ(QStringLiteral("B"), winner(1));
    fullMerge();
    EXPECT_EQ(10, level(2)) << "old level of A";

    wait(1600);
    b.keepAlive();
    a.send(flat(30)); // accepted
    EXPECT_EQ(30, level(1));
    EXPECT_EQ(QStringLiteral("A"), winner(1));
}

// No hold last look: a source that stops sending is lost at the data loss timeout (2.5 s)
TEST_F(ReceiverMerge, SourceLostAtDataLossTimeout)
{
    TestSource a(listener(), "A", 100), b(listener(), "B", 100);
    a.send(flat(10));
    b.send(flat(50));

    for (int i = 0; i < 4; ++i) // 2 s: B still valid
    {
        wait(500);
        a.keepAlive();
    }
    checkSourceExpiration();
    fullMerge();
    EXPECT_EQ(50, level(1)) << "B lost before the data loss timeout";
    EXPECT_TRUE(source(b)->src_valid);

    wait(700); // 2.7 s
    a.keepAlive();
    checkSourceExpiration();
    fullMerge();
    EXPECT_FALSE(source(b)->src_valid) << "B not lost at the data loss timeout";
    EXPECT_EQ(10, level(1));
    EXPECT_EQ(QStringLiteral("A"), winner(1));
}

// A priority change is applied at once (the whole universe is re-merged), but it is not an LTP
// change: back at the same priority, the latest level change wins again (M11)
TEST_F(ReceiverMerge, PriorityChangeRemergesButIsNotLtpChange)
{
    Preferences::Instance().SetRxMergeMode(Preferences::RxMergeMode::LTP);
    TestSource a(listener(), "A", 100), b(listener(), "B", 100);
    a.send(flat(10));
    b.send(flat(50)); // B: latest change
    EXPECT_EQ(50, level(1));

    a.setPriority(150);
    a.keepAlive(); // same levels, higher priority
    EXPECT_EQ(10, level(1)) << "priority change not merged";
    EXPECT_EQ(QStringLiteral("A"), winner(512));

    a.setPriority(100);
    a.keepAlive();
    EXPECT_EQ(50, level(1)) << "priority change counted as an LTP change";
    EXPECT_EQ(QStringLiteral("B"), winner(512));

    // HTP: the same, applied at once
    Preferences::Instance().SetRxMergeMode(Preferences::RxMergeMode::HTP);
    b.setPriority(90);
    b.keepAlive();
    EXPECT_EQ(10, level(1));
    b.setPriority(100);
    b.keepAlive();
    EXPECT_EQ(50, level(1));
}
