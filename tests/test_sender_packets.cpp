// Packet-level tests of the sACN transmit engine (CStreamServer / sACNSentUniverse).
//
// Each test starts one or more sources that unicast to the loopback interface, captures the
// datagrams with plain UDP sockets and checks them with an independent E1.31 parser.
// They cover the features added by this fork (see docs/universe-synchronization.md and
// docs/priority-mode-runtime.md):
//   - Universe Synchronization TX (sync after data, one stream per address and destination)
//   - Force_Synchronization option bit
//   - Per-Source <-> Per-Address (0xDD) switch while sending, including the handover
//   - stopSending() regressions
//
// Timing tolerances are deliberately wide: CI runners have irregular scheduling.
// The capture sockets bind 127.0.0.1:5568 and 127.0.0.2:5568; another program receiving sACN
// unicast on loopback (e.g. a running sACNView) can steal datagrams and make tests fail.

#include "gtest/gtest.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QNetworkDatagram>
#include <QNetworkInterface>
#include <QUdpSocket>
#include <QMap>

#include <algorithm>
#include <array>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <vector>

#include "preferences.h"
#include "sacn/sacnsender.h"
#include "sacn/sacnsyncmaster.h"
#include "sacn/securesacn.h"
#include "sacn/streamcommon.h"

namespace
{

    // ---------------------------------------------------------------------------------------
    // Independent E1.31 parser (does not reuse the packing helpers of the code under test)
    // ---------------------------------------------------------------------------------------

    quint16 be16(const QByteArray & d, int offset)
    {
        return static_cast<quint16>((static_cast<quint8>(d[offset]) << 8) | static_cast<quint8>(d[offset + 1]));
    }

    quint32 be32(const QByteArray & d, int offset)
    {
        return (static_cast<quint32>(be16(d, offset)) << 16) | be16(d, offset + 2);
    }

    struct Packet
    {
        qint64 t = 0; // ms since the capture started
        QHostAddress dest; // capture socket that received it
        bool isData = false;
        bool isSync = false;
        int length = 0;
        QByteArray cid; // 16 raw bytes
        quint8 sequence = 0;
        // Data packets
        quint8 priority = 0;
        quint16 syncAddress = 0; // also set for sync packets
        quint8 options = 0;
        quint16 universe = 0;
        quint8 startCode = 0;
        QByteArray payload;

        bool terminated() const { return options & STREAM_TERMINATED_OPTION; }
        bool forceSync() const { return options & FORCE_SYCHRONIZATION_OPTION; }
        bool isDmx() const { return isData && startCode == STARTCODE_DMX; }
        bool isPap() const { return isData && startCode == STARTCODE_PRIORITY; }
    };

    std::optional<Packet> parsePacket(const QByteArray & d, const QHostAddress & dest, qint64 t)
    {
        static const QByteArray acnId("ASC-E1.17\0\0\0", 12);
        if (d.size() < 44) return std::nullopt;
        if (be16(d, 0) != 0x0010 || d.mid(4, 12) != acnId) return std::nullopt;

        Packet p;
        p.t = t;
        p.dest = dest;
        p.length = static_cast<int>(d.size());
        p.cid = d.mid(22, 16);

        const quint32 rootVector = be32(d, 18);
        const quint32 framingVector = be32(d, 40);

        if (rootVector == VECTOR_ROOT_E131_DATA && framingVector == VECTOR_E131_DATA_PACKET && d.size() >= 126)
        {
            p.isData = true;
            p.priority = static_cast<quint8>(d[108]);
            p.syncAddress = be16(d, 109);
            p.sequence = static_cast<quint8>(d[111]);
            p.options = static_cast<quint8>(d[112]);
            p.universe = be16(d, 113);
            const int propertyCount = be16(d, 123); // includes the start code
            p.startCode = static_cast<quint8>(d[125]);
            p.payload = d.mid(126, std::max(0, propertyCount - 1));
            return p;
        }
        if (rootVector == VECTOR_ROOT_E131_EXTENDED && framingVector == VECTOR_E131_EXTENDED_SYNCHRONIZATION)
        {
            p.isSync = true;
            p.sequence = static_cast<quint8>(d[44]);
            if (d.size() >= 47) p.syncAddress = be16(d, 45);
            return p;
        }
        return std::nullopt; // discovery or other packets: ignored
    }

    QByteArray rawCid(sACNSentUniverse & source)
    {
        QByteArray buf(16, '\0');
        source.cid().Pack(reinterpret_cast<quint8 *>(buf.data()));
        return buf;
    }

    // ---------------------------------------------------------------------------------------
    // Capture
    // ---------------------------------------------------------------------------------------

    const QHostAddress kLoopback1(QStringLiteral("127.0.0.1"));
    const QHostAddress kLoopback2(QStringLiteral("127.0.0.2"));

    class Capture
    {
    public:

        explicit Capture(const std::vector<QHostAddress> & addresses)
        {
            m_clock.start();
            for (const auto & address : addresses)
            {
                auto socket = std::make_unique<QUdpSocket>();
                if (socket->bind(address, STREAM_IP_PORT, QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint))
                    m_sockets.emplace_back(address, std::move(socket));
                else
                    m_errors[address.toString()] = QStringLiteral("bind %1:%2 failed: %3")
                                                       .arg(address.toString())
                                                       .arg(STREAM_IP_PORT)
                                                       .arg(socket->errorString());
            }
        }

        // Empty if the capture socket for address is bound
        QString error(const QHostAddress & address) const { return m_errors.value(address.toString()); }
        qint64 now() const { return m_clock.elapsed(); }

        // Process events (QTimers of the sources) and collect datagrams for ms milliseconds
        void pump(int ms)
        {
            QElapsedTimer t;
            t.start();
            do
            {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 2);
                if (!m_sockets.empty()) m_sockets.front().second->waitForReadyRead(2);
                readAll();
            } while (t.elapsed() < ms);
        }

        // Discard what is pending and what was captured so far
        void reset()
        {
            pump(50);
            m_packets.clear();
        }

        const std::vector<Packet> & packets() const { return m_packets; }

        std::vector<Packet> select(const std::function<bool(const Packet &)> & pred) const
        {
            std::vector<Packet> out;
            std::copy_if(m_packets.begin(), m_packets.end(), std::back_inserter(out), pred);
            return out;
        }

    private:

        void readAll()
        {
            for (auto & [address, socket] : m_sockets)
            {
                while (socket->hasPendingDatagrams())
                {
                    const QNetworkDatagram datagram = socket->receiveDatagram();
                    if (auto p = parsePacket(datagram.data(), address, m_clock.elapsed())) m_packets.push_back(*p);
                }
            }
        }

        QElapsedTimer m_clock;
        std::vector<std::pair<QHostAddress, std::unique_ptr<QUdpSocket>>> m_sockets;
        std::vector<Packet> m_packets;
        QMap<QString, QString> m_errors;
    };

    // ---------------------------------------------------------------------------------------
    // Helpers
    // ---------------------------------------------------------------------------------------

    std::array<quint8, MAX_DMX_ADDRESS> papPattern(quint8 first, quint8 rest)
    {
        std::array<quint8, MAX_DMX_ADDRESS> values;
        values.fill(rest);
        std::fill(values.begin(), values.begin() + 10, first);
        return values;
    }

    bool payloadEqual(const Packet & p, const std::array<quint8, MAX_DMX_ADDRESS> & values)
    {
        return p.payload.size() == MAX_DMX_ADDRESS && std::memcmp(p.payload.constData(), values.data(), MAX_DMX_ADDRESS) == 0;
    }

    bool payloadFlat(const Packet & p, quint8 value)
    {
        return !p.payload.isEmpty()
            && std::all_of(p.payload.begin(), p.payload.end(), [value](char c) { return static_cast<quint8>(c) == value; });
    }

    // A packet sent just before a change can be read just after it (the buffers are also
    // written while the transmit thread runs): within kSettleMs of a change both the old and
    // the new content are accepted
    constexpr qint64 kSettleMs = 50;

    // A packet matching pred arrives within withinMs of time t
    bool arrivesSoon(
        const std::vector<Packet> & packets,
        qint64 t,
        const std::function<bool(const Packet &)> & pred,
        qint64 withinMs = 300)
    {
        return std::any_of(
            packets.begin(),
            packets.end(),
            [&](const Packet & p) { return p.t >= t && p.t < t + withinMs && pred(p); });
    }

    // Largest interval between consecutive packets, also counting the edges of [from, to]
    qint64 maxGap(const std::vector<Packet> & packets, qint64 from, qint64 to)
    {
        qint64 last = from;
        qint64 gap = 0;
        for (const auto & p : packets)
        {
            if (p.t < from || p.t > to) continue;
            gap = std::max(gap, p.t - last);
            last = p.t;
        }
        return std::max(gap, to - last);
    }

    // Sequence numbers +1 per packet (mod 256), whatever the start code
    void expectContinuousSequence(const std::vector<Packet> & packets)
    {
        for (size_t i = 1; i < packets.size(); ++i)
        {
            EXPECT_EQ(static_cast<quint8>(packets[i - 1].sequence + 1), packets[i].sequence)
                << "sequence jump at packet " << i << " (t=" << packets[i].t << " ms)";
        }
    }

} // namespace

// -------------------------------------------------------------------------------------------
// Fixture
// -------------------------------------------------------------------------------------------

class SenderPackets : public ::testing::Test
{
protected:

    static void SetUpTestSuite()
    {
        // The CStreamServer singleton binds its socket to the preferred interface when it is
        // first used: select loopback before any source starts
        for (const auto & iface : QNetworkInterface::allInterfaces())
        {
            if (iface.flags().testFlag(QNetworkInterface::IsLoopBack) && iface.flags().testFlag(QNetworkInterface::IsUp))
            {
                Preferences::Instance().setNetworkInterface(iface);
                s_loopback = true;
                break;
            }
        }
        Preferences::Instance().SetNumSecondsOfSacn(0); // no transmit timeout
    }

    void SetUp() override
    {
        if (!s_loopback) GTEST_SKIP() << "No loopback network interface";
        m_capture = std::make_unique<Capture>(std::vector<QHostAddress>{kLoopback1, kLoopback2});
        ASSERT_TRUE(m_capture->error(kLoopback1).isEmpty()) << m_capture->error(kLoopback1).toStdString();
        m_capture->reset();
    }

    void TearDown() override
    {
        // Let the Stream_Terminated packets of this test go out before the next one
        for (auto & s : m_sources)
            if (s->isSending()) s->stopSending();
        if (m_capture && !m_sources.empty()) m_capture->pump(300);
        CStreamServer::getInstance()->clearSyncFaults();
        m_sources.clear();
    }

    sACNSentUniverse & makeSource(
        quint16 universe,
        quint16 syncAddress = NOT_SYNCHRONIZED_VALUE,
        const QHostAddress & destination = kLoopback1)
    {
        auto source = std::make_unique<sACNSentUniverse>(universe);
        source->setName(QStringLiteral("unit test %1").arg(universe));
        source->setUnicastAddress(destination);
        source->setSynchronization(syncAddress);
        m_sources.push_back(std::move(source));
        return *m_sources.back();
    }

    std::vector<Packet> dataOf(sACNSentUniverse & source, std::optional<quint8> startCode = std::nullopt) const
    {
        const QByteArray cid = rawCid(source);
        return m_capture->select(
            [&](const Packet & p) { return p.isData && p.cid == cid && (!startCode || p.startCode == *startCode); });
    }

    std::vector<Packet> syncsOf(quint16 syncAddress, const QHostAddress & dest = kLoopback1) const
    {
        return m_capture->select(
            [&](const Packet & p) { return p.isSync && p.syncAddress == syncAddress && p.dest == dest; });
    }

    static inline bool s_loopback = false;
    std::unique_ptr<Capture> m_capture;
    std::vector<std::unique_ptr<sACNSentUniverse>> m_sources;
};

// -------------------------------------------------------------------------------------------
// Universe Synchronization TX
// -------------------------------------------------------------------------------------------

// Sync packets follow the data of their group; non-synchronized universes carry address 0
TEST_F(SenderPackets, SyncPacketFollowsGroupData)
{
    constexpr quint16 kSync = 1100;
    auto & u1 = makeSource(3101, kSync);
    auto & u2 = makeSource(3102, kSync);
    auto & u3 = makeSource(3103);
    u1.startSending();
    u2.startSending();
    u3.startSending();

    m_capture->pump(1000); // let the group align on the keep-alive
    m_capture->reset();

    // Explicit types: setLevel(0, 77) would pick setLevel(const quint8 * data = nullptr, int len)
    u1.setLevel(quint16(0), quint8(77)); // only universe 1 changes
    m_capture->pump(2500);

    const auto syncs = syncsOf(kSync);
    ASSERT_GE(syncs.size(), 3u);
    for (const auto & s : syncs) EXPECT_EQ(49, s.length) << "sync packet length";

    // Between two consecutive sync packets both universes of the group have sent data
    const QByteArray cid1 = rawCid(u1), cid2 = rawCid(u2);
    const auto & all = m_capture->packets();
    qint64 previousSyncIndex = -1;
    int checkedGroups = 0;
    for (size_t i = 0; i < all.size(); ++i)
    {
        if (!(all[i].isSync && all[i].syncAddress == kSync && all[i].dest == kLoopback1)) continue;
        if (previousSyncIndex >= 0)
        {
            bool has1 = false, has2 = false;
            for (size_t j = static_cast<size_t>(previousSyncIndex) + 1; j < i; ++j)
            {
                has1 |= all[j].isData && all[j].cid == cid1;
                has2 |= all[j].isData && all[j].cid == cid2;
            }
            EXPECT_TRUE(has1 && has2) << "sync at t=" << all[i].t << " ms without data of both universes";
            ++checkedGroups;
        }
        previousSyncIndex = static_cast<qint64>(i);
    }
    EXPECT_GE(checkedGroups, 2);

    // The changed level of universe 1 went out (and universe 2 with it, checked above)
    const auto d1 = dataOf(u1, STARTCODE_DMX);
    ASSERT_FALSE(d1.empty());
    EXPECT_TRUE(std::any_of(d1.begin(), d1.end(), [](const Packet & p) { return static_cast<quint8>(p.payload[0]) == 77; }));

    for (const auto & p : d1) EXPECT_EQ(kSync, p.syncAddress);
    for (const auto & p : dataOf(u2, STARTCODE_DMX)) EXPECT_EQ(kSync, p.syncAddress);
    const auto d3 = dataOf(u3, STARTCODE_DMX);
    ASSERT_FALSE(d3.empty());
    for (const auto & p : d3) EXPECT_EQ(NOT_SYNCHRONIZED_VALUE, p.syncAddress);
    EXPECT_TRUE(syncsOf(NOT_SYNCHRONIZED_VALUE).empty());
}

// Turning sync off for one universe while sending: address 0 in its packets, the group goes on
TEST_F(SenderPackets, SyncOffDuringTransmission)
{
    constexpr quint16 kSync = 1200;
    auto & u1 = makeSource(3201, kSync);
    auto & u2 = makeSource(3202, kSync);
    u1.startSending();
    u2.startSending();
    m_capture->pump(500);

    u2.setSynchronization(NOT_SYNCHRONIZED_VALUE);
    m_capture->pump(100);
    m_capture->reset();
    m_capture->pump(2000);

    const auto d2 = dataOf(u2, STARTCODE_DMX);
    ASSERT_FALSE(d2.empty());
    for (const auto & p : d2) EXPECT_EQ(NOT_SYNCHRONIZED_VALUE, p.syncAddress);
    for (const auto & p : dataOf(u1, STARTCODE_DMX)) EXPECT_EQ(kSync, p.syncAddress);
    EXPECT_GE(syncsOf(kSync).size(), 2u);
}

// One sync stream per (address, destination), shared by all the sources, with its own CID
TEST_F(SenderPackets, OneSyncStreamPerAddressAndDestination)
{
    if (!m_capture->error(kLoopback2).isEmpty()) GTEST_SKIP() << m_capture->error(kLoopback2).toStdString();
    constexpr quint16 kSyncA = 1300;
    constexpr quint16 kSyncB = 1400;
    auto & u1 = makeSource(3301, kSyncA);
    auto & u2 = makeSource(3302, kSyncA);
    auto & u3 = makeSource(3303, kSyncA);
    auto & u4 = makeSource(3304, kSyncB);
    auto & u5 = makeSource(3305);
    auto & u6 = makeSource(3306, kSyncA, kLoopback2);
    for (auto * s : {&u1, &u2, &u3, &u4, &u5, &u6}) s->startSending();

    m_capture->pump(1000);
    m_capture->reset();
    m_capture->pump(2500);

    const auto syncA1 = syncsOf(kSyncA, kLoopback1);
    const auto syncA2 = syncsOf(kSyncA, kLoopback2);
    const auto syncB1 = syncsOf(kSyncB, kLoopback1);
    ASSERT_GE(syncA1.size(), 2u);
    EXPECT_GE(syncA2.size(), 2u);
    EXPECT_GE(syncB1.size(), 2u);

    // Never two sync packets for the same address in the same run of sync packets (one per tick).
    // With one stream per source there were three in a row (u1, u2, u3).
    {
        int run = 0;
        for (const auto & p : m_capture->packets())
        {
            if (p.dest != kLoopback1) continue;
            if (p.isData)
                run = 0;
            else if (p.isSync && p.syncAddress == kSyncA)
                EXPECT_LE(++run, 1) << "duplicate sync " << kSyncA << " at t=" << p.t << " ms";
        }
    }

    // A single CID for every sync stream, different from the data sources
    const QByteArray syncCid = syncA1.front().cid;
    for (const auto * list : {&syncA1, &syncA2, &syncB1})
        for (const auto & p : *list) EXPECT_EQ(syncCid, p.cid);
    for (auto * s : {&u1, &u2, &u3, &u4, &u5, &u6}) EXPECT_NE(syncCid, rawCid(*s));

    // Sequence +1 per packet in each stream
    expectContinuousSequence(syncA1);
    expectContinuousSequence(syncA2);
    expectContinuousSequence(syncB1);

    // Stopping a source does not restart the stream
    const quint8 lastSequence = syncA1.back().sequence;
    u1.stopSending();
    m_capture->reset();
    m_capture->pump(2000);
    const auto after = syncsOf(kSyncA, kLoopback1);
    ASSERT_FALSE(after.empty());
    EXPECT_EQ(syncCid, after.front().cid);
    EXPECT_NE(0, static_cast<quint8>(after.front().sequence - lastSequence)) << "sequence restarted";
    EXPECT_LT(static_cast<quint8>(after.front().sequence - lastSequence), 20) << "sequence restarted";
    expectContinuousSequence(after);
}

// Force_Synchronization: only in synchronized 0x00 packets, follows the command while sending
TEST_F(SenderPackets, ForceSynchronizationBit)
{
    constexpr quint16 kSync = 1500;
    auto & u10 = makeSource(3310, kSync);
    auto & u11 = makeSource(3311);
    auto & u12 = makeSource(3312, kSync);

    auto pap = papPattern(150, 100);
    u10.setPerChannelPriorities(pap.data());
    u10.setPriorityMode(PriorityMode::PER_ADDRESS);
    u10.setForceSync(true);
    u11.setForceSync(true);
    for (auto * s : {&u10, &u11, &u12}) s->startSending();

    m_capture->pump(1500);

    const auto dmx10 = dataOf(u10, STARTCODE_DMX);
    const auto pap10 = dataOf(u10, STARTCODE_PRIORITY);
    ASSERT_FALSE(dmx10.empty());
    ASSERT_FALSE(pap10.empty());
    for (const auto & p : dmx10) EXPECT_TRUE(p.forceSync()) << "0x00 without Force_Synchronization";
    for (const auto & p : pap10) EXPECT_FALSE(p.forceSync()) << "0xDD with Force_Synchronization";
    for (const auto & p : dataOf(u11)) EXPECT_FALSE(p.forceSync()) << "unsynchronized source";
    for (const auto & p : dataOf(u12)) EXPECT_FALSE(p.forceSync()) << "Force Sync not requested";

    auto checkU10 = [&](bool expected, const char * step)
    {
        m_capture->pump(100);
        m_capture->reset();
        m_capture->pump(1200);
        const auto dmx = dataOf(u10, STARTCODE_DMX);
        ASSERT_FALSE(dmx.empty()) << step;
        for (const auto & p : dmx) EXPECT_EQ(expected, p.forceSync()) << step;
    };

    u10.setForceSync(false);
    checkU10(false, "Force Sync off while sending");
    u10.setForceSync(true);
    checkU10(true, "Force Sync on while sending");
    u10.setSynchronization(NOT_SYNCHRONIZED_VALUE);
    checkU10(false, "sync off while sending");
    u10.setSynchronization(kSync);
    checkU10(true, "sync back on while sending");
}

// -------------------------------------------------------------------------------------------
// Per-Source <-> Per-Address while sending
// -------------------------------------------------------------------------------------------

TEST_F(SenderPackets, PerSourceSendsNoPriorityPackets)
{
    auto & s = makeSource(3401);
    s.startSending();
    m_capture->pump(1500);
    EXPECT_FALSE(dataOf(s, STARTCODE_DMX).empty());
    EXPECT_TRUE(dataOf(s, STARTCODE_PRIORITY).empty());
}

// Per-Address from the start: the very first 0xDD packet carries the requested values
TEST_F(SenderPackets, FirstPriorityPacketIsNotZero)
{
    auto & s = makeSource(3402);
    auto pap = papPattern(150, 60);
    s.setPerChannelPriorities(pap.data());
    s.setPriorityMode(PriorityMode::PER_ADDRESS);
    s.startSending();
    m_capture->pump(1500);

    const auto dd = dataOf(s, STARTCODE_PRIORITY);
    ASSERT_FALSE(dd.empty());
    for (const auto & p : dd) EXPECT_TRUE(payloadEqual(p, pap)) << "0xDD at t=" << p.t << " ms";
}

TEST_F(SenderPackets, SwitchToPerAddressWhileSending)
{
    auto & s = makeSource(3403);
    s.setPerSourcePriority(100);
    s.startSending();
    m_capture->pump(800);
    ASSERT_TRUE(dataOf(s, STARTCODE_PRIORITY).empty());

    auto pap = papPattern(150, 50);
    s.setPerChannelPriorities(pap.data()); // the Transmit window sends the values first
    s.setPriorityMode(PriorityMode::PER_ADDRESS);
    const qint64 tSwitch = m_capture->now();
    m_capture->pump(1500);

    auto dd = dataOf(s, STARTCODE_PRIORITY);
    ASSERT_FALSE(dd.empty());
    EXPECT_LT(dd.front().t - tSwitch, 300) << "0xDD did not start at once";
    for (const auto & p : dd) EXPECT_TRUE(payloadEqual(p, pap)) << "0xDD at t=" << p.t << " ms";

    // New per-address values while sending go out at once
    auto pap2 = papPattern(180, 50);
    s.setPerChannelPriorities(pap2.data());
    const qint64 tNew = m_capture->now();
    m_capture->pump(800);
    dd = dataOf(s, STARTCODE_PRIORITY);
    EXPECT_TRUE(arrivesSoon(dd, tNew, [&](const Packet & p) { return payloadEqual(p, pap2); }))
        << "new per-address values not sent at once";
    for (const auto & p : dd)
        if (p.t >= tNew + kSettleMs) EXPECT_TRUE(payloadEqual(p, pap2)) << "0xDD at t=" << p.t << " ms";

    for (const auto & p : dataOf(s)) EXPECT_FALSE(p.terminated());
    expectContinuousSequence(dataOf(s));
}

// Per-Address -> Per-Source: flat 0xDD for PAP_HANDOVER_MS, then silent stop, no Stream_Terminated
TEST_F(SenderPackets, SwitchToPerSourceHandover)
{
    auto & s = makeSource(3404);
    s.setPerSourcePriority(100);
    auto pap = papPattern(150, 50);
    s.setPerChannelPriorities(pap.data());
    s.setPriorityMode(PriorityMode::PER_ADDRESS);
    s.startSending();
    m_capture->pump(1500);

    s.setPriorityMode(PriorityMode::PER_SOURCE);
    const qint64 tSwitch = m_capture->now();
    m_capture->pump(700); // not a multiple of the 1 s 0xDD interval

    s.setPerSourcePriority(120);
    const qint64 tPriority = m_capture->now();
    m_capture->pump(4500);
    const qint64 tEnd = m_capture->now();

    const auto dd = dataOf(s, STARTCODE_PRIORITY);
    const auto dmx = dataOf(s, STARTCODE_DMX);

    // Flat values at once: the per-source priority, following its changes
    EXPECT_TRUE(arrivesSoon(dd, tSwitch, [](const Packet & p) { return payloadFlat(p, 100); }))
        << "no flat 0xDD after the switch";
    EXPECT_TRUE(arrivesSoon(dd, tPriority, [](const Packet & p) { return payloadFlat(p, 120); }))
        << "flat 0xDD did not follow the priority change";
    for (const auto & p : dd)
    {
        if (p.t >= tSwitch + kSettleMs && p.t < tPriority)
            EXPECT_TRUE(payloadFlat(p, 100)) << "0xDD at t=" << p.t << " ms not flat at 100";
        else if (p.t >= tPriority + kSettleMs)
            EXPECT_TRUE(payloadFlat(p, 120)) << "0xDD at t=" << p.t << " ms not flat at 120";
    }

    EXPECT_TRUE(arrivesSoon(dmx, tPriority, [](const Packet & p) { return p.priority == 120; }))
        << "new per-source priority not sent at once";
    for (const auto & p : dmx)
        if (p.t >= tPriority + kSettleMs) EXPECT_EQ(120, p.priority) << "DMX at t=" << p.t << " ms";

    // Last 0xDD inside the handover, none after it
    ASSERT_FALSE(dd.empty());
    const qint64 lastDd = dd.back().t - tSwitch;
    EXPECT_GE(lastDd, 1800) << "0xDD stopped too early";
    EXPECT_LE(lastDd, sACNSentUniverse::PAP_HANDOVER_MS + 400) << "0xDD still sent after the handover";

    // No Stream_Terminated, DMX continuous
    for (const auto & p : dataOf(s)) EXPECT_FALSE(p.terminated()) << "Stream_Terminated at t=" << p.t << " ms";
    EXPECT_LT(maxGap(dmx, tSwitch, tEnd), 1200) << "gap in the DMX stream";
    expectContinuousSequence(dataOf(s));
}

// Back to Per-Address within the handover: the 0xDD stream goes on with the per-address values
TEST_F(SenderPackets, BackToPerAddressDuringHandover)
{
    auto & s = makeSource(3405);
    s.setPerSourcePriority(100);
    auto pap = papPattern(150, 50);
    s.setPerChannelPriorities(pap.data());
    s.setPriorityMode(PriorityMode::PER_ADDRESS);
    s.startSending();
    m_capture->pump(1200);

    s.setPriorityMode(PriorityMode::PER_SOURCE);
    m_capture->pump(700); // not a multiple of the 1 s 0xDD interval
    s.setPriorityMode(PriorityMode::PER_ADDRESS);
    const qint64 tBack = m_capture->now();
    m_capture->pump(4500);
    const qint64 tEnd = m_capture->now();

    const auto dd = dataOf(s, STARTCODE_PRIORITY);
    EXPECT_TRUE(arrivesSoon(dd, tBack, [&](const Packet & p) { return payloadEqual(p, pap); }))
        << "per-address values not restored at once";
    int after = 0;
    for (const auto & p : dd)
    {
        if (p.t < tBack + kSettleMs) continue;
        EXPECT_TRUE(payloadEqual(p, pap)) << "0xDD at t=" << p.t << " ms";
        ++after;
    }
    EXPECT_GE(after, 3);
    EXPECT_LT(maxGap(dd, tBack, tEnd), 1500) << "0xDD stream interrupted";
    for (const auto & p : dataOf(s)) EXPECT_FALSE(p.terminated());
    expectContinuousSequence(dataOf(s));
}

// Stop in Per-Address: three Stream_Terminated packets on 0x00 and on 0xDD, then silence
TEST_F(SenderPackets, StopPerAddressTerminatesBothStreams)
{
    auto & s = makeSource(3406);
    auto pap = papPattern(150, 50);
    s.setPerChannelPriorities(pap.data());
    s.setPriorityMode(PriorityMode::PER_ADDRESS);
    s.startSending();
    m_capture->pump(1200);

    s.stopSending();
    m_capture->pump(5000);

    const auto dmx = dataOf(s, STARTCODE_DMX);
    const auto dd = dataOf(s, STARTCODE_PRIORITY);
    auto terminatedCount = [](const std::vector<Packet> & v)
    { return std::count_if(v.begin(), v.end(), [](const Packet & p) { return p.terminated(); }); };
    EXPECT_EQ(3, terminatedCount(dmx));
    EXPECT_EQ(3, terminatedCount(dd));
    ASSERT_FALSE(dmx.empty());
    ASSERT_FALSE(dd.empty());
    EXPECT_TRUE(dmx.back().terminated()) << "0x00 packets after Stream_Terminated";
    EXPECT_TRUE(dd.back().terminated()) << "0xDD packets after Stream_Terminated";

    // The three 0xDD terminations go out together, not at the 1 Hz keep-alive: a source restarted
    // within 2 s (same CID, e.g. the next run of a scenario) would be terminated again
    std::vector<qint64> ddTerminated;
    for (const auto & p : dd)
        if (p.terminated()) ddTerminated.push_back(p.t);
    ASSERT_EQ(3u, ddTerminated.size());
    EXPECT_LE(ddTerminated.back() - ddTerminated.front(), 300) << "0xDD Stream_Terminated packets spread over time";
}

// Stop during the handover, then a new source: the handover timer must not touch it
TEST_F(SenderPackets, StopDuringHandoverDoesNotAffectNextSource)
{
    auto & a = makeSource(3407);
    auto pap = papPattern(150, 50);
    a.setPerChannelPriorities(pap.data());
    a.setPriorityMode(PriorityMode::PER_ADDRESS);
    a.startSending();
    m_capture->pump(1200);

    a.setPriorityMode(PriorityMode::PER_SOURCE); // handover timer starts
    const qint64 tSwitch = m_capture->now();
    m_capture->pump(300);
    a.stopSending();
    m_capture->pump(2500); // a's universes are destroyed, their handles become free

    auto & b = makeSource(3408);
    b.setPerChannelPriorities(pap.data());
    b.setPriorityMode(PriorityMode::PER_ADDRESS);
    b.startSending();
    const qint64 tB = m_capture->now();
    m_capture->pump(static_cast<int>(std::max<qint64>(0, tSwitch + sACNSentUniverse::PAP_HANDOVER_MS + 2500 - tB)));
    const qint64 tEnd = m_capture->now();

    const auto ddB = dataOf(b, STARTCODE_PRIORITY);
    ASSERT_FALSE(ddB.empty());
    for (const auto & p : ddB) EXPECT_TRUE(payloadEqual(p, pap));
    EXPECT_LT(maxGap(ddB, tB, tEnd), 1500) << "0xDD of the new source interrupted";
    for (const auto & p : dataOf(b)) EXPECT_FALSE(p.terminated());
}

// stopSending() on a stopped source must not terminate the source that reused its handle
TEST_F(SenderPackets, StopSendingTwiceDoesNotTerminateOtherSource)
{
    m_capture->pump(4000); // universes of the previous tests destroyed: every handle is free
    auto & a = makeSource(3409);
    a.startSending();
    m_capture->pump(500);
    a.stopSending();
    m_capture->pump(3000); // a destroyed: with no other source running, b gets handle 0

    auto & b = makeSource(3410);
    b.startSending();
    m_capture->pump(500);

    a.stopSending(); // second call: used to send Stream_Terminated on handle 0
    m_capture->reset();
    m_capture->pump(2500);

    const auto dmxB = dataOf(b, STARTCODE_DMX);
    ASSERT_FALSE(dmxB.empty());
    for (const auto & p : dmxB) EXPECT_FALSE(p.terminated()) << "Stream_Terminated on the other source";
    EXPECT_TRUE(b.isSending());
}

// Stop without Stream_Terminated (fault injection, roadmap R5.1): 0x00 and 0xDD stop at once
TEST_F(SenderPackets, StopWithoutTerminateIsSilent)
{
    auto & s = makeSource(3411);
    auto pap = papPattern(150, 50);
    s.setPerChannelPriorities(pap.data());
    s.setPriorityMode(PriorityMode::PER_ADDRESS);
    s.startSending();
    m_capture->pump(1200);

    s.stopSending(false);
    const qint64 tStop = m_capture->now();
    m_capture->pump(2500);

    EXPECT_FALSE(s.isSending());
    EXPECT_FALSE(dataOf(s, STARTCODE_DMX).empty());
    EXPECT_FALSE(dataOf(s, STARTCODE_PRIORITY).empty());
    for (const auto & p : dataOf(s))
    {
        EXPECT_FALSE(p.terminated()) << "Stream_Terminated at t=" << p.t << " ms";
        EXPECT_LT(p.t, tStop + kSettleMs) << "packet after the stop, start code " << int(p.startCode);
    }
}

// Stop with Stream_Terminated: the 3 packets go out at once, not at the next keep-alive
TEST_F(SenderPackets, StopTerminatesAtOnce)
{
    auto & s = makeSource(3413);
    s.startSending();
    m_capture->pump(1200);

    s.stopSending();
    const qint64 tStop = m_capture->now();
    m_capture->pump(1500);

    std::vector<Packet> terminated;
    for (const auto & p : dataOf(s, STARTCODE_DMX))
        if (p.terminated()) terminated.push_back(p);
    ASSERT_EQ(3u, terminated.size());
    EXPECT_LT(terminated.front().t, tStop + 100) << "first Stream_Terminated late";
    EXPECT_LT(terminated.back().t, tStop + 300) << "third Stream_Terminated late";
    EXPECT_TRUE(dataOf(s, STARTCODE_DMX).back().terminated()) << "0x00 packets after Stream_Terminated";
}

// Preview_Data changed while sending: both streams carry the new bit at once, nothing restarts
TEST_F(SenderPackets, PreviewChangesWhileSending)
{
    auto & s = makeSource(3412);
    auto pap = papPattern(150, 50);
    s.setPerChannelPriorities(pap.data());
    s.setPriorityMode(PriorityMode::PER_ADDRESS);
    s.startSending();
    m_capture->pump(1200);

    s.setPreview(true);
    const qint64 tOn = m_capture->now();
    m_capture->pump(1300);
    s.setPreview(false);
    const qint64 tOff = m_capture->now();
    m_capture->pump(1300);

    EXPECT_TRUE(s.isPreview() == false);
    auto preview = [](const Packet & p) { return (p.options & PREVIEW_DATA_OPTION) != 0; };
    const auto all = dataOf(s);
    for (const auto & p : all)
    {
        if (p.t < tOn)
            EXPECT_FALSE(preview(p)) << "t=" << p.t << " ms";
        else if (p.t >= tOn + kSettleMs && p.t < tOff)
            EXPECT_TRUE(preview(p)) << "t=" << p.t << " ms, start code " << int(p.startCode);
        else if (p.t >= tOff + kSettleMs)
            EXPECT_FALSE(preview(p)) << "t=" << p.t << " ms, start code " << int(p.startCode);
    }
    EXPECT_TRUE(arrivesSoon(dataOf(s, STARTCODE_DMX), tOn, preview)) << "0x00 without Preview_Data";
    EXPECT_TRUE(arrivesSoon(dataOf(s, STARTCODE_PRIORITY), tOn, preview)) << "0xDD without Preview_Data";
    for (const auto & p : all) EXPECT_FALSE(p.terminated());
    expectContinuousSequence(all);
}

// -------------------------------------------------------------------------------------------
// Fault injection on Universe Synchronization (roadmap R3, docs/fault-injection-sync.md)
// -------------------------------------------------------------------------------------------

namespace
{
    void setSyncFault(quint16 address, const std::function<void(CStreamServer::SyncFault &)> & edit)
    {
        CStreamServer::SyncFault f;
        edit(f);
        CStreamServer::getInstance()->setSyncFault(address, f);
    }

    std::vector<Packet> between(const std::vector<Packet> & packets, qint64 from, qint64 to)
    {
        std::vector<Packet> out;
        for (const auto & p : packets)
            if (p.t >= from && p.t < to) out.push_back(p);
        return out;
    }
} // namespace

// R3.2: suspended sync, the data go on; sync back after the resume
TEST_F(SenderPackets, SyncSuspendStopsSyncKeepsData)
{
    constexpr quint16 kSync = 1501;
    auto & s = makeSource(3501, kSync);
    s.startSending();
    m_capture->pump(1000);

    setSyncFault(kSync, [](auto & f) { f.suspended = true; });
    const qint64 tSuspend = m_capture->now();
    for (int i = 0; i < 10; ++i)
    {
        s.setLevel(static_cast<quint16>(0), static_cast<quint8>(i + 1));
        m_capture->pump(100);
    }
    CStreamServer::getInstance()->clearSyncFault(kSync);
    const qint64 tResume = m_capture->now();
    for (int i = 0; i < 10; ++i)
    {
        s.setLevel(static_cast<quint16>(0), static_cast<quint8>(i + 100));
        m_capture->pump(100);
    }

    EXPECT_TRUE(between(syncsOf(kSync), tSuspend + kSettleMs, tResume).empty()) << "sync packets while suspended";
    EXPECT_GE(between(dataOf(s, STARTCODE_DMX), tSuspend + kSettleMs, tResume).size(), 10u) << "data stopped";
    EXPECT_GE(between(syncsOf(kSync), tResume + kSettleMs, m_capture->now()).size(), 10u) << "sync not resumed";
}

// R3.3: one sync every N ticks of data
TEST_F(SenderPackets, SyncEveryNthDataFrame)
{
    constexpr quint16 kSync = 1502;
    auto & s = makeSource(3502, kSync);
    s.startSending();
    m_capture->pump(500);
    setSyncFault(kSync, [](auto & f) { f.everyN = 3; });
    const qint64 t0 = m_capture->now() + kSettleMs;
    for (int i = 0; i < 30; ++i)
    {
        s.setLevel(static_cast<quint16>(0), static_cast<quint8>(i + 1));
        m_capture->pump(60);
    }
    const qint64 t1 = m_capture->now();
    const auto data = between(dataOf(s, STARTCODE_DMX), t0, t1).size();
    const auto syncs = between(syncsOf(kSync), t0, t1).size();
    ASSERT_GE(data, 30u);
    const double expected = static_cast<double>(data) / 3.0;
    EXPECT_NEAR(static_cast<double>(syncs), expected, 2.0 + expected * 0.15) << data << " data, " << syncs << " sync";
}

// R3.3: sync at its own rate, independent of the data
TEST_F(SenderPackets, SyncOwnRate)
{
    constexpr quint16 kSync = 1503;
    auto & s = makeSource(3503, kSync);
    s.startSending();
    m_capture->pump(500);
    setSyncFault(kSync, [](auto & f) { f.rateHz = 20; });
    const qint64 t0 = m_capture->now() + kSettleMs;
    m_capture->pump(2000);
    const qint64 t1 = m_capture->now();
    const auto syncs = between(syncsOf(kSync), t0, t1).size();
    const auto data = between(dataOf(s, STARTCODE_DMX), t0, t1).size();
    EXPECT_GE(syncs, 30u);
    EXPECT_LE(syncs, 45u);
    EXPECT_LT(data, 10u) << "only keep-alive data expected";
}

// R3.4: every sync arrives the configured delay after the data it follows
TEST_F(SenderPackets, SyncDelayAfterData)
{
    constexpr quint16 kSync = 1504;
    auto & s = makeSource(3504, kSync);
    s.startSending();
    m_capture->pump(500);
    setSyncFault(kSync, [](auto & f) { f.delayMs = 200; });
    const qint64 t0 = m_capture->now() + kSettleMs;
    for (int i = 0; i < 4; ++i)
    {
        s.setLevel(static_cast<quint16>(0), static_cast<quint8>(i + 1));
        m_capture->pump(600);
    }
    const auto data = dataOf(s, STARTCODE_DMX);
    const auto syncs = between(syncsOf(kSync), t0 + 250, m_capture->now());
    ASSERT_GE(syncs.size(), 4u);
    for (const auto & sync : syncs)
    {
        const bool follows = std::any_of(data.begin(), data.end(), [&](const Packet & d) { return sync.t - d.t >= 150 && sync.t - d.t <= 300; });
        EXPECT_TRUE(follows) << "sync at t=" << sync.t << " ms without data 150-300 ms before";
        const bool early = std::any_of(data.begin(), data.end(), [&](const Packet & d) { return sync.t - d.t >= 0 && sync.t - d.t < 100; })
            && !follows;
        EXPECT_FALSE(early) << "sync at t=" << sync.t << " ms right after the data";
    }
}

// R3.5: sync before the data of its tick
TEST_F(SenderPackets, SyncBeforeData)
{
    constexpr quint16 kSync = 1505;
    auto & s = makeSource(3505, kSync);
    s.startSending();
    m_capture->pump(500);
    setSyncFault(kSync, [](auto & f) { f.beforeData = true; });
    const qint64 t0 = m_capture->now() + kSettleMs;
    for (int i = 0; i < 10; ++i)
    {
        s.setLevel(static_cast<quint16>(0), static_cast<quint8>(i + 1));
        m_capture->pump(100);
    }
    const QByteArray cid = rawCid(s);
    const auto stream = m_capture->select([&](const Packet & p) {
        return p.dest == kLoopback1 && p.t >= t0 && ((p.isSync && p.syncAddress == kSync) || (p.isDmx() && p.cid == cid));
    });
    int data = 0;
    int preceded = 0;
    for (size_t i = 1; i < stream.size(); ++i)
    {
        if (!stream[i].isDmx()) continue;
        ++data;
        if (stream[i - 1].isSync) ++preceded;
    }
    ASSERT_GE(data, 10);
    EXPECT_GE(preceded, data - 1) << "data packets not preceded by their sync";
}

// R3.5: every sync packet twice, with the same sequence number
TEST_F(SenderPackets, SyncDuplicate)
{
    constexpr quint16 kSync = 1506;
    auto & s = makeSource(3506, kSync);
    s.startSending();
    m_capture->pump(500);
    setSyncFault(kSync, [](auto & f) { f.duplicate = true; });
    const qint64 t0 = m_capture->now() + kSettleMs;
    for (int i = 0; i < 5; ++i)
    {
        s.setLevel(static_cast<quint16>(0), static_cast<quint8>(i + 1));
        m_capture->pump(150);
    }
    CStreamServer::getInstance()->clearSyncFault(kSync);
    const auto syncs = between(syncsOf(kSync), t0, m_capture->now() - kSettleMs);
    ASSERT_GE(syncs.size(), 10u);
    std::map<quint8, int> perSequence;
    for (const auto & p : syncs) ++perSequence[p.sequence];
    int pairs = 0;
    for (const auto & [sequence, count] : perSequence)
        if (count == 2) ++pairs;
    EXPECT_GE(pairs, static_cast<int>(perSequence.size()) - 2) << "sync packets not duplicated";
}

// R3.5: one jump in the sync sequence
TEST_F(SenderPackets, SyncSequenceJump)
{
    constexpr quint16 kSync = 1507;
    auto & s = makeSource(3507, kSync);
    s.startSending();
    m_capture->pump(1000); // at least the start and one keep-alive
    const qint64 t0 = m_capture->now();
    CStreamServer::getInstance()->skipSyncSequence(kSync, 9);
    for (int i = 0; i < 5; ++i)
    {
        s.setLevel(static_cast<quint16>(0), static_cast<quint8>(i + 1));
        m_capture->pump(100);
    }
    // All the syncs: the jump is on the first one after t0, the previous ones are at the start
    const auto syncs = syncsOf(kSync);
    ASSERT_GE(syncs.size(), 5u);
    ASSERT_LT(syncs.front().t, t0) << "no sync before the jump";
    int jumps = 0;
    for (size_t i = 1; i < syncs.size(); ++i)
    {
        const quint8 step = static_cast<quint8>(syncs[i].sequence - syncs[i - 1].sequence);
        if (step == 10)
            ++jumps;
        else
            EXPECT_EQ(1, step) << "unexpected sequence step at t=" << syncs[i].t;
    }
    EXPECT_EQ(1, jumps);
}

// R3.6: one sync stream per source, with the source CID
TEST_F(SenderPackets, SyncWithSourceCid)
{
    constexpr quint16 kSync = 1508;
    auto & a = makeSource(3508, kSync);
    auto & b = makeSource(3509, kSync);
    a.startSending();
    b.startSending();
    m_capture->pump(500);
    setSyncFault(kSync, [](auto & f) { f.sourceCid = true; });
    const qint64 t0 = m_capture->now() + kSettleMs;
    for (int i = 0; i < 5; ++i)
    {
        a.setLevel(static_cast<quint16>(0), static_cast<quint8>(i + 1));
        b.setLevel(static_cast<quint16>(0), static_cast<quint8>(i + 1));
        m_capture->pump(100);
    }
    const auto syncs = between(syncsOf(kSync), t0, m_capture->now());
    ASSERT_GE(syncs.size(), 10u);
    int fromA = 0;
    int fromB = 0;
    for (const auto & p : syncs)
    {
        if (p.cid == rawCid(a))
            ++fromA;
        else if (p.cid == rawCid(b))
            ++fromB;
        else
            ADD_FAILURE() << "sync with another CID at t=" << p.t;
    }
    EXPECT_GE(fromA, 5);
    EXPECT_GE(fromB, 5);
}

// R3.1: standalone sync master at its rate, with its own CID and no data
TEST_F(SenderPackets, SyncMasterStandalone)
{
    constexpr quint16 kSync = 1509;
    sACNSyncMaster master;
    master.setAddress(kSync);
    master.setDestination(kLoopback1);
    master.setRateHz(20);
    const qint64 t0 = m_capture->now();
    master.start();
    m_capture->pump(2000);
    master.stop();
    const qint64 t1 = m_capture->now();
    m_capture->pump(200);

    const auto syncs = syncsOf(kSync);
    EXPECT_GE(syncs.size(), 35u);
    EXPECT_LE(syncs.size(), 45u);
    QByteArray cid(16, '\0');
    master.cid().Pack(reinterpret_cast<quint8 *>(cid.data()));
    for (const auto & p : syncs)
    {
        EXPECT_EQ(cid, p.cid);
        EXPECT_GE(p.t, t0);
        EXPECT_LE(p.t, t1 + kSettleMs) << "sync after the stop";
    }
    expectContinuousSequence(syncs);
}

// -------------------------------------------------------------------------------------------
// Advanced PAP: fault injection on the 0x00 and 0xDD streams (roadmap R4.2, docs/pap-avanzato.md)
// -------------------------------------------------------------------------------------------

// Silent stop of the 0xDD stream: no 0xDD, no Stream_Terminated, the levels go on; back at once
TEST_F(SenderPackets, PapSuspendIsSilentAndKeepsDmx)
{
    auto & s = makeSource(3601);
    auto pap = papPattern(150, 50);
    s.setPerChannelPriorities(pap.data());
    s.setPriorityMode(PriorityMode::PER_ADDRESS);
    s.startSending();
    m_capture->pump(800);
    ASSERT_FALSE(dataOf(s, STARTCODE_PRIORITY).empty());

    s.setPapSuspended(true);
    const qint64 tSuspend = m_capture->now();
    for (int i = 0; i < 6; ++i)
    {
        s.setLevel(static_cast<quint16>(0), static_cast<quint8>(i + 1));
        m_capture->pump(400);
    }
    s.setPapSuspended(false);
    const qint64 tResume = m_capture->now();
    m_capture->pump(600);

    EXPECT_TRUE(between(dataOf(s, STARTCODE_PRIORITY), tSuspend + kSettleMs, tResume).empty()) << "0xDD while suspended";
    EXPECT_GE(between(dataOf(s, STARTCODE_DMX), tSuspend + kSettleMs, tResume).size(), 6u) << "levels stopped";
    const auto after = between(dataOf(s, STARTCODE_PRIORITY), tResume, m_capture->now());
    ASSERT_FALSE(after.empty()) << "0xDD not resumed";
    EXPECT_LT(after.front().t - tResume, 100) << "0xDD not resumed at once";
    EXPECT_TRUE(payloadEqual(after.front(), pap));
    for (const auto & p : dataOf(s)) EXPECT_FALSE(p.terminated());
    expectContinuousSequence(dataOf(s));
}

// Only 0xDD: the 0x00 stream suspended, the priorities go on; back at once
TEST_F(SenderPackets, DmxSuspendSendsOnlyPriorities)
{
    auto & s = makeSource(3602);
    auto pap = papPattern(150, 50);
    s.setPerChannelPriorities(pap.data());
    s.setPriorityMode(PriorityMode::PER_ADDRESS);
    s.startSending();
    m_capture->pump(800);

    s.setDmxSuspended(true);
    const qint64 tSuspend = m_capture->now();
    s.setLevel(static_cast<quint16>(0), static_cast<quint8>(77)); // held while suspended
    m_capture->pump(2500);
    s.setDmxSuspended(false);
    const qint64 tResume = m_capture->now();
    m_capture->pump(500);

    EXPECT_TRUE(between(dataOf(s, STARTCODE_DMX), tSuspend + kSettleMs, tResume).empty()) << "0x00 while suspended";
    EXPECT_GE(between(dataOf(s, STARTCODE_PRIORITY), tSuspend + kSettleMs, tResume).size(), 2u) << "0xDD stopped";
    const auto after = between(dataOf(s, STARTCODE_DMX), tResume, m_capture->now());
    ASSERT_FALSE(after.empty()) << "0x00 not resumed";
    EXPECT_LT(after.front().t - tResume, 100) << "0x00 not resumed at once";
    EXPECT_EQ(77, static_cast<quint8>(after.front().payload[0])) << "the change made while suspended is sent";
    for (const auto & p : dataOf(s)) EXPECT_FALSE(p.terminated());
}

// Stop while the 0x00 is suspended: the Stream_Terminated packets go out anyway
TEST_F(SenderPackets, StopWhileDmxSuspendedTerminates)
{
    auto & s = makeSource(3603);
    s.startSending();
    m_capture->pump(500);
    s.setDmxSuspended(true);
    m_capture->pump(300);
    s.stopSending();
    m_capture->pump(400);
    int terminated = 0;
    for (const auto & p : dataOf(s, STARTCODE_DMX))
        if (p.terminated()) ++terminated;
    EXPECT_EQ(3, terminated);
    EXPECT_FALSE(s.isDmxSuspended()) << "the suspension ends with the transmission";
}

// 0xDD before 0x00 at start
TEST_F(SenderPackets, DmxStartDelaySendsPrioritiesFirst)
{
    auto & s = makeSource(3604);
    auto pap = papPattern(150, 50);
    s.setPerChannelPriorities(pap.data());
    s.setPriorityMode(PriorityMode::PER_ADDRESS);
    s.setDmxStartDelay(500);
    const qint64 tStart = m_capture->now();
    s.startSending();
    m_capture->pump(1200);

    const auto dd = dataOf(s, STARTCODE_PRIORITY);
    const auto dmx = dataOf(s, STARTCODE_DMX);
    ASSERT_FALSE(dd.empty());
    ASSERT_FALSE(dmx.empty());
    EXPECT_LT(dd.front().t - tStart, 100) << "0xDD not sent at start";
    EXPECT_GE(dmx.front().t - tStart, 400) << "0x00 not held back";
    EXPECT_LT(dmx.front().t - tStart, 700) << "0x00 held back too long";
}

// Slot count of the 0xDD different from the 0x00; changed while sending, silently
TEST_F(SenderPackets, PapSlotCountDiffersFromDmx)
{
    auto & s = makeSource(3605);
    auto pap = papPattern(150, 50);
    s.setPerChannelPriorities(pap.data());
    s.setPriorityMode(PriorityMode::PER_ADDRESS);
    s.setPapSlotCount(100);
    s.startSending();
    m_capture->pump(800);
    s.setPapSlotCount(200);
    const qint64 tChange = m_capture->now();
    m_capture->pump(800);

    for (const auto & p : dataOf(s, STARTCODE_DMX)) EXPECT_EQ(static_cast<qsizetype>(MAX_DMX_ADDRESS), p.payload.size());
    const auto dd = dataOf(s, STARTCODE_PRIORITY);
    ASSERT_FALSE(between(dd, 0, tChange).empty());
    for (const auto & p : between(dd, 0, tChange)) EXPECT_EQ(100, p.payload.size());
    // The old stream is removed before the change returns: every later 0xDD has the new size (the
    // first one goes out at once, the next keep-alive only after 1 s)
    const auto after = between(dd, tChange, m_capture->now());
    ASSERT_FALSE(after.empty()) << "0xDD not restarted";
    for (const auto & p : after)
    {
        EXPECT_EQ(200, p.payload.size());
        EXPECT_EQ(QByteArray(reinterpret_cast<const char *>(pap.data()), 200), p.payload);
    }
    for (const auto & p : dataOf(s)) EXPECT_FALSE(p.terminated());
}

// Keep-alive rate of the 0xDD
TEST_F(SenderPackets, PapKeepAliveRate)
{
    auto & s = makeSource(3606);
    s.setPriorityMode(PriorityMode::PER_ADDRESS);
    s.setPapRate(10);
    s.startSending();
    m_capture->pump(500);
    const qint64 t0 = m_capture->now();
    m_capture->pump(2000);
    const auto dd = between(dataOf(s, STARTCODE_PRIORITY), t0, m_capture->now());
    EXPECT_GE(dd.size(), 15u);
    EXPECT_LE(dd.size(), 25u);
}

// -------------------------------------------------------------------------------------------
// Source fault injection (roadmap R5, docs/fault-injection.md)
// -------------------------------------------------------------------------------------------

namespace
{
    // Sequence steps different from +1 between consecutive packets (mod 256), with their index
    std::vector<std::pair<size_t, quint8>> sequenceAnomalies(const std::vector<Packet> & packets)
    {
        std::vector<std::pair<size_t, quint8>> out;
        for (size_t i = 1; i < packets.size(); ++i)
        {
            const quint8 step = static_cast<quint8>(packets[i].sequence - packets[i - 1].sequence);
            if (step != 1) out.emplace_back(i, step);
        }
        return out;
    }
} // namespace

// R5.3: both streams stop for the pause, without Stream_Terminated, then go on by themselves
TEST_F(SenderPackets, SourcePauseResumesAlone)
{
    auto & s = makeSource(3701);
    auto pap = papPattern(150, 50);
    s.setPerChannelPriorities(pap.data());
    s.setPriorityMode(PriorityMode::PER_ADDRESS);
    s.startSending();
    m_capture->pump(800);

    const qint64 tPause = m_capture->now();
    s.pause(1000);
    s.setLevel(static_cast<quint16>(0), static_cast<quint8>(42)); // sent at the end of the pause
    m_capture->pump(1600);

    EXPECT_TRUE(between(dataOf(s), tPause + kSettleMs, tPause + 950).empty()) << "packets during the pause";
    const auto dmx = between(dataOf(s, STARTCODE_DMX), tPause + 950, m_capture->now());
    const auto dd = between(dataOf(s, STARTCODE_PRIORITY), tPause + 950, m_capture->now());
    ASSERT_FALSE(dmx.empty()) << "0x00 not resumed";
    ASSERT_FALSE(dd.empty()) << "0xDD not resumed";
    EXPECT_LT(dmx.front().t - tPause, 1150);
    EXPECT_LT(dd.front().t - tPause, 1150);
    EXPECT_EQ(42, static_cast<quint8>(dmx.front().payload[0])) << "the change made during the pause is sent";
    for (const auto & p : dataOf(s)) EXPECT_FALSE(p.terminated());
    expectContinuousSequence(dataOf(s));
    EXPECT_TRUE(s.isSending());
}

// R5.2: 3 Stream_Terminated packets on 0x00 (none on 0xDD), then the same source goes on
TEST_F(SenderPackets, TerminateAndResume)
{
    auto & s = makeSource(3702);
    auto pap = papPattern(150, 50);
    s.setPerChannelPriorities(pap.data());
    s.setPriorityMode(PriorityMode::PER_ADDRESS);
    s.startSending();
    m_capture->pump(800);

    const qint64 tTerminate = m_capture->now();
    s.terminateAndResume(800);
    m_capture->pump(1800);

    const auto dmx = dataOf(s, STARTCODE_DMX);
    std::vector<Packet> terminated;
    std::copy_if(dmx.begin(), dmx.end(), std::back_inserter(terminated), [](const Packet & p) { return p.terminated(); });
    ASSERT_EQ(3u, terminated.size());
    EXPECT_LT(terminated.back().t - tTerminate, 200) << "Stream_Terminated packets not sent at once";
    for (const auto & p : dataOf(s, STARTCODE_PRIORITY)) EXPECT_FALSE(p.terminated()) << "Stream_Terminated on 0xDD";

    const qint64 tLast = terminated.back().t;
    const auto resumed = between(dmx, tLast + 1, m_capture->now());
    ASSERT_FALSE(resumed.empty()) << "0x00 not resumed";
    EXPECT_FALSE(resumed.front().terminated());
    EXPECT_GE(resumed.front().t - tLast, 750) << "gap too short";
    EXPECT_LT(resumed.front().t - tLast, 1000) << "gap too long";
    EXPECT_TRUE(between(dataOf(s, STARTCODE_PRIORITY), tTerminate + kSettleMs, tTerminate + 750).empty()) << "0xDD during the gap";
    EXPECT_FALSE(between(dataOf(s, STARTCODE_PRIORITY), tTerminate + 750, m_capture->now()).empty()) << "0xDD not resumed";
    EXPECT_TRUE(s.isSending());
}

// Draft sACN has no Stream_Terminated: terminateAndResume() does nothing, the suspensions stay
TEST_F(SenderPackets, TerminateAndResumeIgnoredInDraft)
{
    auto & s = makeSource(3703);
    s.setProtocolVersion(sACNProtocolDraft);
    s.startSending();
    s.setDmxSuspended(true);
    s.terminateAndResume(100);
    EXPECT_TRUE(s.isDmxSuspended()) << "shown as resumed, but the stream is still suspended";
    EXPECT_TRUE(s.isSending());
}

// Pathway Secure in per-address mode: the 0xDD packets are signed with the password of the source,
// as the 0x00 ones, also after a password change while sending
TEST_F(SenderPackets, SecurePasswordOnBothStreams)
{
    const QHostAddress address(QStringLiteral("127.0.0.4"));
    QUdpSocket socket;
    if (!socket.bind(address, STREAM_IP_PORT, QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint))
        GTEST_SKIP() << "cannot bind 127.0.0.4";

    // Password fingerprints (start of the postamble) seen for each start code
    std::map<quint8, std::set<QByteArray>> seen;
    const auto collect = [&](int ms) {
        seen.clear();
        m_capture->pump(ms);
        while (socket.hasPendingDatagrams())
        {
            const QByteArray d = socket.receiveDatagram().data();
            constexpr int kPostamble = static_cast<int>(PathwaySecure::RootLayer::POSTAMBLE_SIZE);
            if (d.size() < STREAM_HEADER_SIZE + kPostamble) continue;
            seen[static_cast<quint8>(d[STREAM_HEADER_SIZE - 1])].insert(d.mid(d.size() - kPostamble, 4));
        }
    };

    auto & s = makeSource(3704, NOT_SYNCHRONIZED_VALUE, address);
    s.setProtocolVersion(sACNProtocolPathwaySecure);
    s.setSecurePassword(QStringLiteral("abc"));
    auto pap = papPattern(150, 50);
    s.setPerChannelPriorities(pap.data());
    s.setPriorityMode(PriorityMode::PER_ADDRESS);
    s.startSending();
    collect(1500);
    ASSERT_EQ(1u, seen[STARTCODE_DMX].size());
    EXPECT_EQ(seen[STARTCODE_DMX], seen[STARTCODE_PRIORITY]) << "0xDD signed with another password";
    const auto first = seen[STARTCODE_DMX];

    s.setSecurePassword(QStringLiteral("other"));
    collect(100); // packets around the change
    collect(1500);
    ASSERT_EQ(1u, seen[STARTCODE_DMX].size());
    EXPECT_NE(first, seen[STARTCODE_DMX]);
    EXPECT_EQ(seen[STARTCODE_DMX], seen[STARTCODE_PRIORITY]) << "0xDD still signed with the old password";
}

// R5.5: the 0x00 packets of a source while its levels change every 60 ms (each change also
// brings 3 quick repeats), with the sequence anomaly injected in the middle
class SenderSequenceFaults : public SenderPackets
{
protected:

    std::vector<Packet> runFault(quint16 universe, CStreamServer::SequenceFault fault, int value)
    {
        auto & s = makeSource(universe);
        s.startSending();
        for (int i = 0; i < 8; ++i)
        {
            s.setLevel(static_cast<quint16>(0), static_cast<quint8>(i + 1));
            m_capture->pump(60);
        }
        s.injectSequenceFault(static_cast<int>(fault), value);
        for (int i = 0; i < 8; ++i)
        {
            s.setLevel(static_cast<quint16>(0), static_cast<quint8>(i + 100));
            m_capture->pump(60);
        }
        return dataOf(s, STARTCODE_DMX);
    }
};

TEST_F(SenderSequenceFaults, Drop)
{
    const auto dmx = runFault(3703, CStreamServer::SequenceFault::Drop, 2);
    const auto anomalies = sequenceAnomalies(dmx);
    ASSERT_EQ(1u, anomalies.size());
    EXPECT_EQ(3, anomalies.front().second) << "2 packets lost";
}

TEST_F(SenderSequenceFaults, Jump)
{
    const auto dmx = runFault(3704, CStreamServer::SequenceFault::Jump, 10);
    const auto anomalies = sequenceAnomalies(dmx);
    ASSERT_EQ(1u, anomalies.size());
    EXPECT_EQ(11, anomalies.front().second);
}

TEST_F(SenderSequenceFaults, Duplicate)
{
    const auto dmx = runFault(3705, CStreamServer::SequenceFault::Duplicate, 1);
    const auto anomalies = sequenceAnomalies(dmx);
    ASSERT_EQ(1u, anomalies.size());
    EXPECT_EQ(0, anomalies.front().second);
    const size_t i = anomalies.front().first;
    EXPECT_EQ(dmx[i - 1].payload, dmx[i].payload) << "not the same packet";
}

TEST_F(SenderSequenceFaults, Old)
{
    const auto dmx = runFault(3706, CStreamServer::SequenceFault::Old, 5);
    const auto anomalies = sequenceAnomalies(dmx);
    ASSERT_EQ(2u, anomalies.size());
    EXPECT_EQ(static_cast<quint8>(-4), anomalies[0].second) << "4 numbers back from the last one sent";
    EXPECT_EQ(5, anomalies[1].second) << "the sequence goes on from the last one sent";
    EXPECT_EQ(anomalies[0].first + 1, anomalies[1].first);
}

TEST_F(SenderSequenceFaults, Reset)
{
    const auto dmx = runFault(3707, CStreamServer::SequenceFault::Reset, 1);
    const auto anomalies = sequenceAnomalies(dmx);
    ASSERT_EQ(1u, anomalies.size());
    EXPECT_EQ(0, dmx[anomalies.front().first].sequence);
    EXPECT_GT(dmx[anomalies.front().first - 1].sequence, 10) << "too few packets before the reset";
}

// R5.7: source priority above 200 (not valid in E1.31) in the header, as set
TEST_F(SenderPackets, SourcePriorityAbove200)
{
    auto & s = makeSource(3708);
    s.setPerSourcePriority(250);
    s.startSending();
    m_capture->pump(300);
    const auto dmx = dataOf(s, STARTCODE_DMX);
    ASSERT_FALSE(dmx.empty());
    for (const auto & p : dmx) EXPECT_EQ(250, p.priority);
}

// -------------------------------------------------------------------------------------------
// Transmit buffers written under the transmit lock (docs/lock-buffer-trasmissione.md)
// -------------------------------------------------------------------------------------------

// The levels change all together (all 0 / all 255) as fast as possible while the source sends:
// every packet carries one of the two frames, never part of each
TEST_F(SenderPackets, LevelsNeverMixedInOnePacket)
{
    auto & s = makeSource(3801);
    s.startSending();
    m_capture->pump(300);

    std::array<quint8, MAX_DMX_ADDRESS> frame;
    QElapsedTimer t;
    t.start();
    int writes = 0;
    while (t.elapsed() < 2000)
    {
        for (int i = 0; i < 200; ++i, ++writes)
        {
            frame.fill(writes % 2 ? 255 : 0);
            s.setLevel(frame.data(), MAX_DMX_ADDRESS);
        }
        m_capture->pump(1);
    }
    m_capture->pump(200);

    const auto dmx = dataOf(s, STARTCODE_DMX);
    ASSERT_GE(dmx.size(), 40u);
    int mixed = 0;
    for (const auto & p : dmx)
        if (!payloadFlat(p, 0) && !payloadFlat(p, 255)) ++mixed;
    EXPECT_EQ(0, mixed) << "packets with part of two frames, out of " << dmx.size();
}

// The same for the per-address priorities (0xDD)
TEST_F(SenderPackets, PrioritiesNeverMixedInOnePacket)
{
    auto & s = makeSource(3802);
    auto low = papPattern(50, 50);
    auto high = papPattern(150, 150);
    s.setPerChannelPriorities(low.data());
    s.setPriorityMode(PriorityMode::PER_ADDRESS);
    s.setPapRate(50); // more 0xDD packets in the window
    s.startSending();
    m_capture->pump(300);

    QElapsedTimer t;
    t.start();
    int writes = 0;
    while (t.elapsed() < 2000)
    {
        for (int i = 0; i < 200; ++i, ++writes) s.setPerChannelPriorities(writes % 2 ? high.data() : low.data());
        m_capture->pump(1);
    }
    m_capture->pump(200);

    const auto dd = dataOf(s, STARTCODE_PRIORITY);
    ASSERT_GE(dd.size(), 40u);
    int mixed = 0;
    for (const auto & p : dd)
        if (!payloadFlat(p, 50) && !payloadFlat(p, 150)) ++mixed;
    EXPECT_EQ(0, mixed) << "0xDD packets with part of two sets, out of " << dd.size();
}

// -------------------------------------------------------------------------------------------
// Review fixes
// -------------------------------------------------------------------------------------------

// The transmit timeout of a stopped transmission does not stop the next one
TEST_F(SenderPackets, TransmitTimeoutRestartsWithTheSource)
{
    struct RestoreTimeout
    {
        ~RestoreTimeout() { Preferences::Instance().SetNumSecondsOfSacn(0); }
    } restore;
    Preferences::Instance().SetNumSecondsOfSacn(1);

    auto & s = makeSource(3901);
    s.startSending();
    m_capture->pump(500);
    s.stopSending();
    s.startSending();
    // The first timer (if left running) would fire 1 s after the first start, i.e. now + 500 ms
    m_capture->pump(700);
    EXPECT_TRUE(s.isSending()) << "stopped by the timeout of the previous transmission";
    // Its own timeout still applies
    m_capture->pump(600);
    EXPECT_FALSE(s.isSending());
}

// A 0xDD keep-alive rate above the maximum rate of the source is capped at that maximum, also when
// set before Start (it fell back to the E1.11 minimum rate of 1 Hz)
TEST_F(SenderPackets, PapRateAboveMaxFpsIsCapped)
{
    auto & s = makeSource(3902);
    auto pap = papPattern(150, 100);
    s.setPerChannelPriorities(pap.data());
    s.setPriorityMode(PriorityMode::PER_ADDRESS);
    s.setSendFrequency(E131_DATA_KEEP_ALIVE_FREQUENCY, 20);
    s.setPapRate(40);
    s.startSending();
    m_capture->pump(150);
    const qint64 from = m_capture->now();
    m_capture->pump(500);

    const auto dd = between(dataOf(s, STARTCODE_PRIORITY), from, m_capture->now());
    EXPECT_GE(dd.size(), 5u) << "0xDD packets in 0.5 s, expected about 10 (1 Hz gives 0 or 1)";
    EXPECT_LE(dd.size(), 13u) << "0xDD packets in 0.5 s, expected about 10";
}

// Bar effects and setLevel with an offset stay inside the slots of a short packet
TEST_F(SenderPackets, LevelWritesStayInsideShortPackets)
{
    auto & s = makeSource(3903);
    s.setSlotCount(100);
    s.startSending();
    // Slots of the last data packet, once the change has gone out
    const auto lastPayload = [&]() {
        m_capture->pump(100);
        const auto dmx = dataOf(s, STARTCODE_DMX);
        EXPECT_FALSE(dmx.empty());
        const QByteArray payload = dmx.empty() ? QByteArray() : dmx.back().payload;
        EXPECT_EQ(100, payload.size());
        return payload.size() == 100 ? payload : QByteArray(100, '\0');
    };

    s.setVerticalBar(31, 255); // slots 31, 63, 95 (127... are outside)
    auto payload = lastPayload();
    EXPECT_EQ(255, static_cast<quint8>(payload[95]));
    EXPECT_EQ(0, static_cast<quint8>(payload[99]));

    s.setHorizontalBar(3, 200); // slots 96-127: only 96-99 exist
    payload = lastPayload();
    EXPECT_EQ(200, static_cast<quint8>(payload[96]));
    EXPECT_EQ(200, static_cast<quint8>(payload[99]));
    EXPECT_EQ(0, static_cast<quint8>(payload[95]));

    std::array<quint8, 50> data;
    for (size_t i = 0; i < data.size(); ++i) data[i] = static_cast<quint8>(i + 1);
    s.setLevel(data.data(), static_cast<int>(data.size()), 90); // only slots 90-99
    payload = lastPayload();
    EXPECT_EQ(1, static_cast<quint8>(payload[90]));
    EXPECT_EQ(10, static_cast<quint8>(payload[99]));
}

// The sync master keeps its rate also when 1000 / rate is not a whole number of milliseconds
// (400 Hz: a 3 ms timer gave 333 Hz)
TEST_F(SenderPackets, SyncMasterRateNotRoundedToMilliseconds)
{
    constexpr quint16 kSync = 1510;
    sACNSyncMaster master;
    master.setAddress(kSync);
    master.setDestination(kLoopback1);
    master.setRateHz(400);
    const qint64 t0 = m_capture->now();
    master.start();
    m_capture->pump(1000);
    master.stop();
    const qint64 t1 = m_capture->now();
    m_capture->pump(50);

    const auto syncs = syncsOf(kSync);
    const double seconds = static_cast<double>(t1 - t0) / 1000.0;
    const double rate = static_cast<double>(syncs.size()) / seconds;
    EXPECT_GE(rate, 355.0); // a 3 ms timer gave 333 Hz
    EXPECT_LE(rate, 430.0);
    expectContinuousSequence(syncs);
}

// A universe with a lower maximum rate does not hold back the faster universes of its sync group
// (the group waited for every universe still inside its minimum interval)
TEST_F(SenderPackets, SyncGroupNotHeldBySlowerUniverse)
{
    constexpr quint16 kSync = 1530;
    auto & fast = makeSource(3911, kSync);
    auto & slow = makeSource(3912, kSync);
    slow.setSendFrequency(E131_DATA_KEEP_ALIVE_FREQUENCY, 2); // at most one packet every 500 ms
    fast.startSending();
    slow.startSending();
    m_capture->pump(1200);

    // Ten changes 60 ms apart: at 44 Hz every one goes out, at 2 Hz most are lost
    for (int i = 1; i <= 10; ++i)
    {
        fast.setLevel(quint16(0), quint8(i));
        m_capture->pump(60);
    }
    m_capture->pump(200);

    std::set<quint8> seen;
    for (const auto & p : dataOf(fast, STARTCODE_DMX))
        if (!p.payload.isEmpty()) seen.insert(static_cast<quint8>(p.payload[0]));
    int sent = 0;
    for (int i = 1; i <= 10; ++i) sent += seen.count(static_cast<quint8>(i)) ? 1 : 0;
    EXPECT_GE(sent, 9) << "level changes of the faster universe sent";
    EXPECT_FALSE(syncsOf(kSync).empty());
}

// An explicit suspension during a timed fault stays: the end of the fault does not resume the stream
TEST_F(SenderPackets, SuspendDuringTimedFaultStays)
{
    auto & s = makeSource(3913);
    s.startSending();
    m_capture->pump(300);

    // Pause of 400 ms, then Suspend 0x00 during it: still silent after the end of the pause
    s.pause(400);
    m_capture->pump(100);
    s.setDmxSuspended(true);
    const qint64 tSuspend = m_capture->now();
    m_capture->pump(900);
    EXPECT_TRUE(between(dataOf(s, STARTCODE_DMX), tSuspend + kSettleMs, m_capture->now()).empty())
        << "0x00 resumed by the end of the pause";

    // Explicit resume: data again
    s.setDmxSuspended(false);
    qint64 tResume = m_capture->now();
    m_capture->pump(300);
    EXPECT_FALSE(between(dataOf(s, STARTCODE_DMX), tResume, m_capture->now()).empty()) << "0x00 not resumed";

    // Terminate & Resume, then Suspend 0x00 at once: the termination is cancelled, the stream
    // stays suspended and, resumed, goes on without Stream_Terminated
    s.terminateAndResume(300);
    s.setDmxSuspended(true);
    m_capture->pump(800);
    s.setDmxSuspended(false);
    tResume = m_capture->now();
    m_capture->pump(1500);
    const auto after = between(dataOf(s, STARTCODE_DMX), tResume + kSettleMs, m_capture->now());
    ASSERT_FALSE(after.empty()) << "0x00 not resumed after the cancelled Terminate & Resume";
    for (const auto & p : after) EXPECT_FALSE(p.terminated()) << "Stream_Terminated at t=" << p.t << " ms";
    EXPECT_TRUE(s.isSending());
}

// Clearing the faults of a sync address drops a sequence jump that no sync packet used yet
TEST_F(SenderPackets, ClearSyncFaultDropsPendingSkip)
{
    constexpr quint16 kSync = 1531;
    auto & s = makeSource(3914, kSync);
    s.startSending();
    m_capture->pump(600); // the sync stream exists: a jump would show between two packets

    CStreamServer::getInstance()->skipSyncSequence(kSync, 5);
    CStreamServer::getInstance()->clearSyncFault(kSync);
    s.setLevel(quint16(0), quint8(1)); // data, hence sync packets, at once
    m_capture->pump(1000);

    const auto syncs = syncsOf(kSync);
    ASSERT_GE(syncs.size(), 2u);
    expectContinuousSequence(syncs);
}

// Universes of a sync group with close maximum rates (44 and 40 Hz) wait for each other and keep
// their rate (excusing the slower one made both miss each other: about 22 Hz)
TEST_F(SenderPackets, SyncGroupCloseRatesKeepTheirRate)
{
    constexpr quint16 kSync = 1532;
    auto & a = makeSource(3915, kSync);
    auto & b = makeSource(3916, kSync);
    b.setSendFrequency(E131_DATA_KEEP_ALIVE_FREQUENCY, 40);
    a.startSending();
    b.startSending();
    m_capture->pump(300);

    // Both change every 10 ms for 1 s: each sends at its maximum rate, about 40 Hz together
    const qint64 from = m_capture->now();
    for (int i = 0; i < 100; ++i)
    {
        a.setLevel(quint16(0), quint8(i));
        b.setLevel(quint16(0), quint8(i));
        m_capture->pump(10);
    }
    const auto bData = between(dataOf(b, STARTCODE_DMX), from, m_capture->now());
    EXPECT_GE(bData.size(), 30u) << "packets of the 40 Hz universe in 1 s";
}

// A source restarted by a change keeps its levels (from the first packet) and its suspensions; with
// the same CID and universe (Slot Count) it sends no Stream_Terminated
TEST_F(SenderPackets, RestartKeepsLevels)
{
    auto & s = makeSource(3917);
    s.startSending();
    s.setLevel(quint16(0), quint8(200));
    s.setLevel(quint16(9), quint8(77));
    m_capture->pump(200);

    // New CID: every packet of the new stream has the levels (dataOf(): current CID)
    s.setCID(CID::CreateCid());
    m_capture->pump(300);
    auto dmx = dataOf(s, STARTCODE_DMX);
    ASSERT_FALSE(dmx.empty()) << "no data with the new CID";
    for (const auto & p : dmx) EXPECT_EQ(200, static_cast<quint8>(p.payload[0])) << "packet without the levels at t=" << p.t << " ms";
    EXPECT_EQ(77, static_cast<quint8>(dmx.back().payload[9]));

    // New Slot Count: same stream, no Stream_Terminated
    s.setSlotCount(256);
    m_capture->pump(300);
    dmx = dataOf(s, STARTCODE_DMX);
    for (const auto & p : dmx) EXPECT_FALSE(p.terminated()) << "Stream_Terminated at t=" << p.t << " ms";
    ASSERT_FALSE(dmx.empty());
    EXPECT_EQ(256, dmx.back().payload.size());
    EXPECT_EQ(200, static_cast<quint8>(dmx.back().payload[0]));

    // Suspend 0x00 goes on across a restart
    s.setDmxSuspended(true);
    s.setCID(CID::CreateCid());
    m_capture->pump(300);
    EXPECT_TRUE(dataOf(s, STARTCODE_DMX).empty()) << "0x00 sent while suspended";
    EXPECT_TRUE(s.isDmxSuspended());
}

// Stop and start at once with the same CID: the old streams do not terminate the new ones
TEST_F(SenderPackets, QuickRestartNotTerminatedByOldStream)
{
    auto & s = makeSource(3918);
    auto pap = papPattern(150, 100);
    s.setPerChannelPriorities(pap.data());
    s.setPriorityMode(PriorityMode::PER_ADDRESS);
    s.startSending();
    m_capture->pump(500);

    s.stopSending();
    s.startSending();
    const qint64 tStart = m_capture->now();
    m_capture->pump(2500); // past the 0xDD keep-alive

    for (const auto & p : between(dataOf(s), tStart + kSettleMs, m_capture->now()))
        EXPECT_FALSE(p.terminated()) << "Stream_Terminated after the restart, start code " << int(p.startCode) << " at t=" << p.t << " ms";
    EXPECT_FALSE(between(dataOf(s, STARTCODE_DMX), tStart + kSettleMs, m_capture->now()).empty());
}

// A sync master stopped and started again goes on with its sequence: restarting from 1, a receiver
// that saw the same CID would drop the packets as old ones
TEST_F(SenderPackets, SyncMasterRestartKeepsSequence)
{
    constexpr quint16 kSync = 1533;
    sACNSyncMaster master;
    master.setAddress(kSync);
    master.setDestination(kLoopback1);
    master.setRateHz(30);
    master.start();
    m_capture->pump(400);
    master.stop();
    m_capture->pump(100);
    master.start();
    m_capture->pump(400);
    master.stop();
    m_capture->pump(50);

    const auto syncs = syncsOf(kSync);
    ASSERT_GE(syncs.size(), 10u);
    expectContinuousSequence(syncs);
}

// Started with its levels: the first packet already has them (not a frame of 0 before)
TEST_F(SenderPackets, StartWithLevelsFirstPacket)
{
    auto & s = makeSource(3919);
    QByteArray levels(512, '\0');
    levels[0] = char(255);
    levels[511] = char(9);
    s.startSending(false, levels);
    m_capture->pump(300);
    const auto dmx = dataOf(s, STARTCODE_DMX);
    ASSERT_FALSE(dmx.empty());
    for (const auto & p : dmx) EXPECT_EQ(255, static_cast<quint8>(p.payload[0])) << "packet without the levels at t=" << p.t << " ms";
    EXPECT_EQ(9, static_cast<quint8>(dmx.front().payload[511]));
}

// Stop in per-address mode and start at once in per-source mode, same CID: the 0xDD stream left
// terminating does not terminate the source
TEST_F(SenderPackets, QuickRestartPerSourceAfterPerAddress)
{
    auto & s = makeSource(3920);
    auto pap = papPattern(150, 100);
    s.setPerChannelPriorities(pap.data());
    s.setPriorityMode(PriorityMode::PER_ADDRESS);
    s.startSending();
    m_capture->pump(500);

    s.stopSending();
    s.setPriorityMode(PriorityMode::PER_SOURCE);
    s.startSending();
    const qint64 tStart = m_capture->now();
    m_capture->pump(1000);
    for (const auto & p : between(dataOf(s), tStart + kSettleMs, m_capture->now()))
        EXPECT_FALSE(p.terminated()) << "Stream_Terminated after the restart, start code " << int(p.startCode) << " at t=" << p.t << " ms";
}
