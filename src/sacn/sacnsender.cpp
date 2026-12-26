// Copyright 2016 Tom Steer
// http://www.tomsteer.net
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

#include "sacnsender.h"
#include <algorithm>
#include <memory>
#include <set>
#include <vector>

#include "CID.h"
#include "ipaddr.h"
#include "securesacn.h"
#include "defpack.h"
#include "streamcommon.h"
#include "tock.h"

#include <QCoreApplication>
#include <QDebug>
#include <QThread>
#include <QTimer>
#include <QUuid>

#include "preferences.h"
#include "sacnsynchronization.h"

using namespace std::chrono_literals;
#if defined(Q_OS_UNIX)
constexpr auto tickLoopInterval = 100us; // Each packet is late by up to one interval: 1ms gave 43.3 Hz instead of 44
#elif defined(Q_OS_WIN)
constexpr auto tickLoopInterval = 0ms; // Don't use on Windows
#endif
const auto tickLoopPriority = QThread::LowestPriority;

sACNSentUniverse::sACNSentUniverse(int universe)
    : m_isSending(false)
    , m_handle(0)
    , m_slotData(nullptr)
    , m_slotCount(DMX_SLOT_MAX)
    , m_priority(100)
    , m_name("New Source")
    , m_universe(universe)
    , m_priorityMode(PriorityMode::PER_SOURCE)
    , m_perChannelPriorities(nullptr)
    , m_priorityActive(false)
    , m_papHandoverTimer(Q_NULLPTR)
    , m_preview(false)
    , m_version(sACNProtocolRelease)
    , m_checkTimeoutTimer(Q_NULLPTR)
    , m_synchronization(NOT_SYNCHRONIZED_VALUE)
    , m_forceSync(false)
    , m_minSendFreq(E131_DATA_KEEP_ALIVE_FREQUENCY)
    , m_maxSendFreq(E1_11::MAX_REFRESH_RATE_HZ)
{
    m_papValues.fill(m_priority);
}

sACNSentUniverse::~sACNSentUniverse()
{
    stopSending();
}

void sACNSentUniverse::startSending(bool preview, const QByteArray & levels)
{
    Q_ASSERT(isSending() == false);
    if (!levels.isEmpty()) m_startLevels = levels;

    quint8 options = NO_OPTIONS_VALUE;

    CStreamServer * streamServer = CStreamServer::getInstance();
    if (m_cid.isNull()) m_cid = CID::CreateCid();

    if (preview) options += PREVIEW_DATA_OPTION;
    m_preview = preview;

    m_maxSendFreq = std::clamp(
        m_maxSendFreq,
        m_minSendFreq,
        Preferences::Instance().GetTXRateOverride() ? std::numeric_limits<decltype(m_maxSendFreq)>::max()
                                                    : E1_11::MAX_REFRESH_RATE_HZ);

    CIPAddr unicastAddress;
    if (!m_unicastAddress.isNull()) unicastAddress = CIPAddr(m_unicastAddress);

    // DMX Data (0x00) server
    // Force_Synchronization only applies to the synchronized DMX data (CStreamServer drops it otherwise)
    const quint8 dmxOptions = m_forceSync ? (options | FORCE_SYCHRONIZATION_OPTION) : options;
    streamServer->CreateUniverse(
        m_cid,
        qPrintable(m_name),
        m_priority,
        m_synchronization,
        dmxOptions,
        STARTCODE_DMX,
        m_universe,
        m_slotCount,
        m_slotData,
        m_handle,
        m_minSendFreq,
        m_maxSendFreq,
        unicastAddress,
        m_version);
    streamServer->setSecurePassword(m_handle, m_password);
    // Levels of the first packet (the caller's, or those before a restart), written before it goes out
    if (!m_startLevels.isEmpty())
    {
        streamServer->editUniverse(m_handle, m_slotData, [&]() {
            memcpy(m_slotData, m_startLevels.constData(), std::min<int>(m_startLevels.size(), m_slotCount));
            return false; // marked dirty below
        });
        m_startLevels.clear();
    }
    // Fault injection: 0x00 suspended, or held back so that the 0xDD goes out first
    // (before the first dirty mark, or the TickLoop could send it in between)
    if (m_dmxSuspended || m_dmxStartDelayMs > 0) streamServer->setUniverseSuspended(m_handle, true);
    streamServer->SetUniverseDirty(m_handle);
    if (!m_dmxSuspended && m_dmxStartDelayMs > 0)
    {
        if (!m_dmxStartTimer)
        {
            m_dmxStartTimer = new QTimer(this);
            m_dmxStartTimer->setSingleShot(true);
            m_dmxStartTimer->setTimerType(Qt::PreciseTimer);
            connect(m_dmxStartTimer, &QTimer::timeout, this, &sACNSentUniverse::endDmxStartDelay);
        }
        m_dmxStartTimer->start(m_dmxStartDelayMs);
    }

    // Per-Address (0xdd) server
    if (m_priorityMode == PriorityMode::PER_ADDRESS) createPriorityUniverse();

    m_isSending = true;

    int seconds = Preferences::Instance().GetNumSecondsOfSacn();
    if (seconds > 0 && m_transmitTimeoutEnabled)
    {
        if (!m_checkTimeoutTimer)
        {
            m_checkTimeoutTimer = new QTimer(this);
            m_checkTimeoutTimer->setSingleShot(true);
            connect(m_checkTimeoutTimer, &QTimer::timeout, this, &sACNSentUniverse::doTimeout);
        }
        m_checkTimeoutTimer->start(1000 * seconds);
    }
}

void sACNSentUniverse::stopSending(bool terminate)
{
    // Not sending: m_handle may now belong to another source (handles are reused), don't touch it
    if (!m_isSending) return;

    if (m_papHandoverTimer) m_papHandoverTimer->stop();
    if (m_dmxStartTimer) m_dmxStartTimer->stop();
    // The transmit timeout belongs to this transmission: left running it would stop the next one early
    if (m_checkTimeoutTimer) m_checkTimeoutTimer->stop();
    // Fault injection suspensions end with the transmission
    m_dmxSuspended = m_papSuspended = false;

    // Without terminate the streams are removed at once: no Stream_Terminated packets
    const auto stop = [terminate](uint handle)
    {
        if (terminate)
            CStreamServer::getInstance()->DestroyUniverse(handle);
        else
            CStreamServer::getInstance()->RemoveUniverse(handle);
    };

    stop(m_handle);
    m_handle = 0;
    m_isSending = false;

    // The 0xDD stream exists independently of the current mode (it may be in the handover)
    if (m_priorityActive)
    {
        stop(m_priorityHandle);
        m_priorityHandle = 0;
        m_priorityActive = false;
        m_perChannelPriorities = nullptr;
    }
}

// The level setters write the packet buffer under the transmit lock (CStreamServer::editUniverse):
// a packet never goes out with part of the old and part of the new levels

void sACNSentUniverse::setLevel(quint16 address, quint8 value)
{
    Q_ASSERT(address < DMX_SLOT_MAX);
    if (address >= m_slotCount) return;
    if (isSending())
    {
        CStreamServer::getInstance()->editUniverse(m_handle, m_slotData, [&]() {
            if (m_slotData[address] == value) return false;
            m_slotData[address] = value;
            return true;
        });
    }
}

void sACNSentUniverse::setLevelRange(quint16 start, quint16 end, quint8 value)
{
    Q_ASSERT(start < DMX_SLOT_MAX);
    Q_ASSERT(end < DMX_SLOT_MAX);

    if (start > end) std::swap(start, end);
    if (start >= m_slotCount || end >= m_slotCount) return;
    if (isSending())
    {
        const size_t len = end - start + 1;
        CStreamServer::getInstance()->editUniverse(m_handle, m_slotData, [&]() {
            if (std::all_of(m_slotData + start, m_slotData + start + len, [value](quint8 v) { return v == value; }))
                return false;
            memset(m_slotData + start, value, len);
            return true;
        });
    }
}

void sACNSentUniverse::setLevel(const quint8 * data, int len, int start)
{
    Q_ASSERT((start + len) <= DMX_SLOT_MAX);
    // Never past the slots of the packet (start > 0 leaves fewer of them)
    if (start < 0 || start >= m_slotCount || len <= 0) return;
    len = qMin(len, static_cast<decltype(len)>(m_slotCount) - start);
    if (isSending())
    {
        CStreamServer::getInstance()->editUniverse(m_handle, m_slotData, [&]() {
            if (memcmp(data, m_slotData + start, static_cast<size_t>(len)) == 0) return false;
            memcpy(m_slotData + start, data, static_cast<size_t>(len));
            return true;
        });
    }
}

void sACNSentUniverse::setLevel(const QByteArray &data)
{
    if (isSending())
    {
        const size_t len = std::min<size_t>(static_cast<size_t>(data.length()), m_slotCount);
        CStreamServer::getInstance()->editUniverse(m_handle, m_slotData, [&]() {
            if (memcmp(data.data(), m_slotData, len) == 0) return false;
            memcpy(m_slotData, data.data(), len);
            return true;
        });
    }
}

void sACNSentUniverse::setVerticalBar(quint16 index, quint8 level)
{
    Q_ASSERT(index < 32);

    if (isSending())
    {
        CStreamServer::getInstance()->editUniverse(m_handle, m_slotData, [&]() {
            memset(m_slotData, 0, m_slotCount);
            // Every 32 slots, within the slots of the packet (the buffer holds only m_slotCount)
            for (int slot = index; slot < m_slotCount; slot += 32) m_slotData[slot] = level;
            return true;
        });
    }
}

void sACNSentUniverse::setHorizontalBar(quint16 index, quint8 level)
{
    Q_ASSERT(index < 16);

    if (isSending())
    {
        CStreamServer::getInstance()->editUniverse(m_handle, m_slotData, [&]() {
            memset(m_slotData, 0, m_slotCount);
            // The buffer holds only m_slotCount slots
            const int first = 32 * index;
            if (first < m_slotCount) memset(m_slotData + first, level, std::min(32, m_slotCount - first));
            return true;
        });
    }
}

void sACNSentUniverse::setName(const QString & name)
{
    auto tmpStr = name.trimmed();
    tmpStr.truncate(MAX_SOURCE_NAME_LEN);
    m_name = tmpStr;
    if (isSending())
    {
        QByteArray arr = name.toUtf8();
        CStreamServer::getInstance()->setUniverseName(m_handle, arr.constData());
    }
}

void sACNSentUniverse::setPriorityMode(PriorityMode mode)
{
    if (m_priorityMode == mode) return;
    m_priorityMode = mode;
    if (!m_isSending) return; // applied by the next startSending()

    if (mode == PriorityMode::PER_ADDRESS)
    {
        // Back to per-address during the handover: reuse the 0xDD stream with the requested values
        if (m_papHandoverTimer) m_papHandoverTimer->stop();
        if (m_priorityActive)
            writePriorityBuffer();
        else
            createPriorityUniverse();
    }
    else if (m_priorityActive)
    {
        // Per-address -> per-source handover: flat 0xDD values first, silent stop later
        if (!m_papHandoverTimer)
        {
            m_papHandoverTimer = new QTimer(this);
            m_papHandoverTimer->setSingleShot(true);
            connect(m_papHandoverTimer, &QTimer::timeout, this, &sACNSentUniverse::endPapHandover);
        }
        m_papHandoverTimer->start(PAP_HANDOVER_MS);
        writePriorityBuffer();
    }
}


void sACNSentUniverse::setDmxSuspended(bool suspended)
{
    m_dmxSuspended = suspended;
    if (!m_isSending) return;
    if (m_dmxStartTimer) m_dmxStartTimer->stop(); // an explicit command ends the start delay
    CStreamServer::getInstance()->setUniverseSuspended(m_handle, suspended);
    if (!suspended) CStreamServer::getInstance()->SetUniverseDirty(m_handle);
}

void sACNSentUniverse::setPapSuspended(bool suspended)
{
    m_papSuspended = suspended;
    if (!m_isSending || !m_priorityActive) return;
    CStreamServer::getInstance()->setUniverseSuspended(m_priorityHandle, suspended);
    if (!suspended) CStreamServer::getInstance()->SetUniverseDirty(m_priorityHandle);
}

void sACNSentUniverse::endDmxStartDelay()
{
    if (!m_isSending || m_dmxSuspended) return;
    CStreamServer::getInstance()->setUniverseSuspended(m_handle, false);
    CStreamServer::getInstance()->SetUniverseDirty(m_handle);
}

void sACNSentUniverse::setPapSlotCount(quint16 count)
{
    count = std::min<quint16>(count, MAX_DMX_ADDRESS);
    if (count == m_papSlotCount) return;
    m_papSlotCount = count;
    if (!m_isSending || !m_priorityActive) return;
    // New size: the 0xDD stream restarts silently (no Stream_Terminated), same mode and values
    CStreamServer::getInstance()->RemoveUniverse(m_priorityHandle);
    m_priorityHandle = 0;
    m_priorityActive = false;
    m_perChannelPriorities = nullptr;
    createPriorityUniverse();
}

void sACNSentUniverse::setPapRate(float hz)
{
    m_papRate = std::max(0.0f, hz);
    if (!m_isSending || !m_priorityActive) return;
    CStreamServer::getInstance()->setKeepAliveRate(m_priorityHandle, papKeepAliveRate());
}

void sACNSentUniverse::pause(int ms)
{
    if (!m_isSending) return;
    if (m_dmxStartTimer) m_dmxStartTimer->stop();
    // The timed fault replaces the explicit suspensions: both streams go on at its end
    m_dmxSuspended = false;
    m_papSuspended = false;
    CStreamServer::getInstance()->suspendFor(m_handle, ms);
    if (m_priorityActive) CStreamServer::getInstance()->suspendFor(m_priorityHandle, ms);
}

void sACNSentUniverse::terminateAndResume(int gapMs)
{
    // Draft sACN has no Stream_Terminated: nothing to do, and the suspensions stay as they are
    if (!m_isSending || m_version == sACNProtocolDraft) return;
    if (m_dmxStartTimer) m_dmxStartTimer->stop();
    m_dmxSuspended = false;
    m_papSuspended = false;
    CStreamServer::getInstance()->terminateAndResume(m_handle, gapMs);
    // The 3 Stream_Terminated packets on 0x00 take a few tens of ms (quick repeats)
    if (m_priorityActive) CStreamServer::getInstance()->suspendFor(m_priorityHandle, std::max(0, gapMs) + 100);
}

void sACNSentUniverse::injectSequenceFault(int fault, int value)
{
    if (!m_isSending) return;
    CStreamServer::getInstance()->injectSequenceFault(m_handle, static_cast<CStreamServer::SequenceFault>(fault), value);
}
void sACNSentUniverse::endPapHandover()
{
    if (!m_isSending || !m_priorityActive || m_priorityMode != PriorityMode::PER_SOURCE) return;

    // No Stream_Terminated: receivers keep the (flat) 0xDD values until their data loss
    // timeout, then use the per-source priority, which has the same value
    CStreamServer::getInstance()->RemoveUniverse(m_priorityHandle);
    m_priorityHandle = 0;
    m_priorityActive = false;
    m_perChannelPriorities = nullptr;
}

void sACNSentUniverse::createPriorityUniverse()
{
    if (m_priorityActive) return;

    const quint8 options = m_preview ? PREVIEW_DATA_OPTION : NO_OPTIONS_VALUE;
    CIPAddr unicastAddress;
    if (!m_unicastAddress.isNull()) unicastAddress = CIPAddr(m_unicastAddress);

    m_priorityActive = CStreamServer::getInstance()->CreateUniverse(
        m_cid,
        qPrintable(m_name),
        m_priority,
        NOT_SYNCHRONIZED_VALUE,
        options,
        STARTCODE_PRIORITY,
        m_universe,
        effectivePapSlotCount(),
        m_perChannelPriorities,
        m_priorityHandle,
        papKeepAliveRate(),
        m_maxSendFreq,
        unicastAddress,
        m_version);

    if (m_priorityActive) CStreamServer::getInstance()->setSecurePassword(m_priorityHandle, m_password);
    // Fill the buffer before the first packet goes out (it would otherwise carry all zeros,
    // i.e. "do not use this source", for one packet)
    if (m_priorityActive && m_papSuspended) CStreamServer::getInstance()->setUniverseSuspended(m_priorityHandle, true);
    if (m_priorityActive) writePriorityBuffer();
}

void sACNSentUniverse::writePriorityBuffer()
{
    if (!m_priorityActive || !m_perChannelPriorities) return;

    // Under the transmit lock, like the levels: a 0xDD packet never goes out half old, half new
    const bool handover = m_papHandoverTimer && m_papHandoverTimer->isActive();
    CStreamServer::getInstance()->editUniverse(m_priorityHandle, m_perChannelPriorities, [&]() {
        if (handover)
        {
            // Handover to per-source: every address at the per-source priority.
            // 0 in 0xDD means "do not use this source for this address", so never go below 1.
            memset(m_perChannelPriorities, std::max<quint8>(1, m_priority), effectivePapSlotCount());
        }
        else
        {
            memcpy(m_perChannelPriorities, m_papValues.data(), effectivePapSlotCount());
        }
        return true;
    });
}

void sACNSentUniverse::setPerChannelPriorities(quint8 * priorities)
{
    // Always kept, so that a 0xDD stream created later starts with these values
    memcpy(m_papValues.data(), priorities, MAX_DMX_ADDRESS);

    // Sent only in per-address mode (during the handover the flat values stay)
    if (isSending() && m_priorityMode == PriorityMode::PER_ADDRESS) writePriorityBuffer();
}

void sACNSentUniverse::setPerSourcePriority(quint8 priority)
{
    m_priority = priority;
    if (m_isSending)
    {
        CStreamServer::getInstance()->setUniversePriority(m_handle, priority);
        CStreamServer::getInstance()->SetUniverseDirty(m_handle); // send the new value now
        if (m_priorityActive)
        {
            CStreamServer::getInstance()->setUniversePriority(m_priorityHandle, priority);
            // During the handover the flat 0xDD values follow the per-source priority
            if (m_priorityMode == PriorityMode::PER_SOURCE) writePriorityBuffer();
        }
    }
}

void sACNSentUniverse::setPreview(bool preview)
{
    if (m_preview == preview) return;
    m_preview = preview;
    if (!m_isSending) return; // applied by the next startSending()

    CStreamServer::getInstance()->OptionsPreviewData(m_handle, preview);
    CStreamServer::getInstance()->SetUniverseDirty(m_handle);
    if (m_priorityActive)
    {
        CStreamServer::getInstance()->OptionsPreviewData(m_priorityHandle, preview);
        CStreamServer::getInstance()->SetUniverseDirty(m_priorityHandle);
    }
}

void sACNSentUniverse::setProtocolVersion(StreamingACNProtocolVersion version)
{
    m_version = version;
}

void sACNSentUniverse::copyLevels(quint8 * dest)
{
    memcpy(dest, m_slotData, MAX_DMX_ADDRESS);
}

void sACNSentUniverse::setUniverse(int universe)
{
    if (m_universe == universe) return;
    m_universe = universe;
    if (m_isSending) restartSending(m_slotCount, false);

    emit universeChange();
}

void sACNSentUniverse::setSynchronization(quint16 address)
{
    if (m_synchronization == address) return;
    m_synchronization = address;
    if (m_isSending)
    {
        CStreamServer::getInstance()->setSynchronizationAddress(m_handle, m_synchronization);
    }

    emit synchronizationChange();
}

void sACNSentUniverse::setForceSync(bool force)
{
    if (m_forceSync == force) return;
    m_forceSync = force;
    if (m_isSending)
    {
        CStreamServer::getInstance()->setForceSynchronization(m_handle, m_forceSync);
    }

    emit forceSyncChange();
}

void sACNSentUniverse::setCID(CID cid)
{
    if (m_cid == cid) return;
    m_cid = cid;
    if (m_isSending) restartSending(m_slotCount, false);

    emit cidChange();
}

void sACNSentUniverse::setSlotCount(quint16 slotCount)
{
    if (m_slotCount == slotCount) return;
    const quint16 previous = m_slotCount;
    m_slotCount = slotCount;
    if (m_isSending) restartSending(previous, true);

    emit slotCountChange();
}

void sACNSentUniverse::setSecurePassword(const QString & password)
{
    if (m_password == password) return;
    m_password = password;
    if (m_isSending) // used from the next packet, on both streams
    {
        CStreamServer::getInstance()->setSecurePassword(m_handle, m_password);
        if (m_priorityActive) CStreamServer::getInstance()->setSecurePassword(m_priorityHandle, m_password);
    }

    emit passwordChange();
}

void sACNSentUniverse::setSendFrequency(float minimum, float maximum)
{
    if (minimum == m_minSendFreq && maximum == m_maxSendFreq) return;
    m_minSendFreq = minimum;
    m_maxSendFreq = maximum;
    if (isSending())
    {
        CStreamServer::getInstance()->setSendFrequency(m_handle, m_minSendFreq, m_maxSendFreq);
    }

    emit sendFrequencyChange();
}

void sACNSentUniverse::restartSending(quint16 slotsSent, bool sameStream)
{
    // The new streams have new packet buffers (CreateUniverse): startSending() writes the levels sent
    // so far in them before the first packet, and the fault injection suspensions go on
    m_startLevels = QByteArray(reinterpret_cast<const char *>(m_slotData), std::min<int>(slotsSent, MAX_DMX_ADDRESS));
    const bool dmxSuspended = m_dmxSuspended;
    const bool papSuspended = m_papSuspended;
    // Same CID and universe (slot count): no Stream_Terminated, receivers keep the source
    stopSending(!sameStream);
    m_dmxSuspended = dmxSuspended;
    m_papSuspended = papSuspended;
    startSending(m_preview);
}

void sACNSentUniverse::doTimeout()
{
    stopSending();
    emit sendingTimeout();
    qDebug() << "Source " << this->name() << " timeout";
}

CStreamServer * CStreamServer::m_instance = Q_NULLPTR;

CStreamServer * CStreamServer::getInstance()
{
    if (!m_instance) m_instance = new CStreamServer();
    return m_instance;
}

void CStreamServer::shutdown()
{
    if (m_instance) m_instance->deleteLater();
    m_instance = Q_NULLPTR;
}

CStreamServer::CStreamServer()
    : m_thread_stop(false)
    , m_syncCid(CID::CreateCid())
{
    m_sendsock = new sACNTxSocket(Preferences::Instance().networkInterface());

    m_sendsock->bind();

    m_thread = new QThread();
    connect(m_thread, &QThread::started, this, &CStreamServer::TickLoop);
    connect(m_thread, &QThread::finished, this, &QThread::deleteLater);
    this->moveToThread(m_thread);
    m_thread->setObjectName(QString("Interface %1 TX").arg(m_sendsock->multicastInterface().name()));
    m_thread->start();
    m_thread->setPriority(tickLoopPriority);
}

CStreamServer::~CStreamServer()
{
    //Clean up the sequence numbers
    for (seqiter it3 = m_seqmap.begin(); it3 != m_seqmap.end(); ++it3)
    {
        if (it3->second.second)
        {
            delete it3->second.second;
            it3->second.second = Q_NULLPTR;
        }
    }

    m_thread_stop = true;
    m_thread->quit();
    m_thread->wait();

    for (auto & syncSender : m_syncSenders)
        delete syncSender.second;
    m_syncSenders.clear();
}

//Returns a pointer to the storage location for the universe, adding if
//need be.
//The newly-added location contains sequence number 0.
quint8 * CStreamServer::GetPSeq(const CID & cid, quint16 universe)
{
    cidanduniverse identifier(cid, universe);

    seqiter it = m_seqmap.find(identifier);
    if (it != m_seqmap.end())
    {
        ++it->second.first;
        return it->second.second;
    }
    quint8 * p = new quint8;
    if (!p) return Q_NULLPTR;
    *p = 0;
    m_seqmap.insert(std::pair<cidanduniverse, seqref>(identifier, seqref(1, p)));
    return p;
}

//Removes a reference to the storage location for the universe, removing
//completely if need be.
void CStreamServer::RemovePSeq(const CID & cid, quint16 universe)
{
    cidanduniverse identifier(cid, universe);

    seqiter it = m_seqmap.find(identifier);

    if (it != m_seqmap.end())
    {
        --it->second.first;
        if (it->second.first <= 0)
        {
            delete it->second.second;
            m_seqmap.erase(it);
        }
    }
}

void CStreamServer::TickLoop()
{
    qDebug()
        << "sACNSender"
        << QThread::currentThreadId()
        << ": Starting with priority"
        << this->thread()->priority()
        << " and tickLoopInterval"
        << std::chrono::duration_cast<std::chrono::microseconds>(tickLoopInterval).count()
        << "us";

    Q_ASSERT(this->thread()->priority() == tickLoopPriority);

    while (!m_thread_stop)
    {
        // Windows: no sleep, but give the turn to a thread waiting for m_writeMutex (level and
        // priority writes, editUniverse): otherwise this loop takes the lock back at once and the
        // writer can wait for a long time. Returns at once if no other thread is ready.
        if (tickLoopInterval.count())
            QThread::usleep(std::chrono::duration_cast<std::chrono::microseconds>(tickLoopInterval).count());
        else
            QThread::yieldCurrentThread();

        QMutexLocker locker(&m_writeMutex);

        // Fault injection: end of a timed suspension (suspendFor, terminateAndResume), before the
        // sync groups are computed so that the universe goes on with its group
        for (auto & u : m_multiverse)
        {
            if (u.psend && u.suspended && u.auto_resume && u.resume_timer.Expired())
            {
                u.suspended = false;
                u.auto_resume = false;
                u.isdirty = true;
            }
        }

        // Universe Synchronization (E1.31-2018 section 11), pass 1:
        // collect the sync addresses with at least one universe due to send in this tick.
        // All the other universes sharing that address are sent in the same tick,
        // so that a single sync packet makes receivers apply a coherent frame.
        // A group waits while one of its universes is still inside its minimum interval: universes
        // sent together reach the end of the interval a few microseconds apart, and without the
        // wait a busy loop (Windows, no sleep) sent the first one alone. Exception: a universe whose
        // interval ends later than one whole minimum interval of a universe due to send (a much
        // lower maximum rate) does not hold back the faster one; it joins the group at the first
        // send after its own interval. Close rates still wait for each other and keep their rate.
        // The lists are members: the loop runs continuously and they keep their capacity
        m_syncFiring.clear();
        m_syncInside.clear();
        m_syncWaiting.clear();
        const auto firing = [this](quint16 address) {
            return std::find_if(m_syncFiring.begin(), m_syncFiring.end(), [address](const auto & f) { return f.first == address; });
        };
        const auto isWaiting = [this](quint16 address) {
            return std::find(m_syncWaiting.begin(), m_syncWaiting.end(), address) != m_syncWaiting.end();
        };
        for (const auto & u : m_multiverse)
        {
            if (!u.psend || u.suspended || u.sync_address == NOT_SYNCHRONIZED_VALUE) continue;
            const auto left = u.min_interval.Remaining(); // one clock read: 0 = expired
            if (left > tock::resolution_t::zero())
            {
                m_syncInside.emplace_back(u.sync_address, left);
                continue;
            }
            if (!(u.isdirty || u.num_suppress_remaining || u.send_interval.Expired())) continue;
            const auto interval = u.min_interval.GetInterval();
            const auto f = firing(u.sync_address);
            if (f == m_syncFiring.end())
                m_syncFiring.emplace_back(u.sync_address, interval);
            else
                f->second = std::min(f->second, interval);
        }
        for (const auto & [address, left] : m_syncInside)
        {
            const auto f = firing(address);
            if ((f == m_syncFiring.end() || left <= f->second) && !isWaiting(address)) m_syncWaiting.push_back(address);
        }
        m_syncFiring.erase(
            std::remove_if(m_syncFiring.begin(), m_syncFiring.end(), [&](const auto & f) { return isWaiting(f.first); }),
            m_syncFiring.end());
        // Sync packets to send after all the data of this tick
        std::set<syncKey> pendingSync;

        // Fault injection R3.5: sync before the data of the tick (counted for everyN here)
        std::set<quint16> syncSentBefore;
        {
            std::set<syncKey> beforeKeys;
            for (const auto & [address, shortest] : m_syncFiring)
            {
                const SyncFault & fault = syncFaultOf(address);
                if (!fault.beforeData || fault.suspended || fault.rateHz > 0) continue;
                syncSentBefore.insert(address);
                if (++m_syncFireCount[address] % static_cast<unsigned int>(std::max(1, fault.everyN)) != 0) continue;
                const auto keys = syncKeysOf(address);
                beforeKeys.insert(keys.begin(), keys.end());
            }
            sendSynchronization(beforeKeys);
        }

        for (auto it = m_multiverse.begin(); it != m_multiverse.end(); ++it)
        {
            //Too soon to send?
            //E1.31:2016 6.6.1
            if (!it->min_interval.Expired()) continue;

            // Fault injection: suspended stream (setUniverseSuspended)
            if (it->suspended) continue;

            // Synchronized universe whose group is waiting (see pass 1): send with the group later
            if (it->sync_address != NOT_SYNCHRONIZED_VALUE && isWaiting(it->sync_address)) continue;

            //If this has been send 3 times (or more?) with a termination flag
            //then it's time to kill it
            if (it->num_terminates >= 3)
            {
                if (it->resume_after_terminate >= 0)
                {
                    // Fault injection R5.2: the stream goes on after a pause, as the same source
                    SetStreamTerminated(it->psend, false);
                    it->num_terminates = 0;
                    it->num_suppress_remaining = 0;
                    it->suspended = true;
                    it->auto_resume = true;
                    it->resume_timer.SetInterval(std::chrono::milliseconds(it->resume_after_terminate));
                    it->resume_after_terminate = -1;
                    continue;
                }
                DoDestruction(it->handle);
            }

            // Another universe of the same sync group is sending in this tick
            const bool syncForced = it->sync_address != NOT_SYNCHRONIZED_VALUE
                && firing(it->sync_address) != m_syncFiring.end();

            //If valid, either a dirty, still about to supress rate, send_interval or sync group will cause a send
            if (it->psend && (it->isdirty || it->num_suppress_remaining || it->send_interval.Expired() || syncForced))
            {
                // E1.31:2016 6.6.2 (clause 1) logic
                if (it->isdirty && it->start_code == STARTCODE_DMX)
                    it->num_suppress_remaining = 3;
                else if (it->num_suppress_remaining)
                    --it->num_suppress_remaining;

                //Add the sequence number and send
                quint8 * pseq = GetPSeq(it->cid, it->number);
                // Fault injection R5.5: one-shot sequence anomaly
                quint8 sequence = *pseq;
                bool advance = true;
                bool write = true;
                int copies = 1;
                switch (it->seq_fault)
                {
                    case SequenceFault::Drop:
                        write = false;
                        if (--it->seq_fault_value <= 0) it->seq_fault = SequenceFault::None;
                        break;
                    case SequenceFault::Jump:
                        *pseq = static_cast<quint8>(*pseq + it->seq_fault_value);
                        sequence = *pseq;
                        it->seq_fault = SequenceFault::None;
                        break;
                    case SequenceFault::Duplicate:
                        copies = 2;
                        it->seq_fault = SequenceFault::None;
                        break;
                    case SequenceFault::Old:
                        sequence = static_cast<quint8>(*pseq - it->seq_fault_value);
                        advance = false;
                        it->seq_fault = SequenceFault::None;
                        break;
                    case SequenceFault::Reset:
                        *pseq = 0;
                        sequence = 0;
                        it->seq_fault = SequenceFault::None;
                        break;
                    case SequenceFault::None: break;
                }
                SetStreamHeaderSequence(it->psend, sequence, it->version == sACNProtocolDraft);
                if (advance) (*pseq)++;

                // Pathway Connectivity Secure DMX Protocol
                if (it->version == sACNProtocolPathwaySecure)
                    PathwaySecure::ApplyStreamSecurity(it->psend, it->sendsize, it->cid, it->password);

                // Write to the wire
                for (int copy = 0; write && copy < copies; ++copy)
                {
                    quint64 result = m_sendsock
                                         ->writeDatagram((char *)it->psend, it->sendsize, it->sendaddr, STREAM_IP_PORT);

                    if (result != it->sendsize)
                    {
                        qDebug() << "Error sending datagram : " << m_sendsock->errorString();
                    }
                }

                if (GetStreamTerminated(it->psend))
                {
                    it->num_terminates++;
                }

                // Queue a sync packet for this sync address, whatever the source.
                // The set collapses all the sources of the group into one packet per destination.
                // Unicast data -> unicast sync to the same receiver; multicast -> sync universe multicast group
                if (it->sync_address != NOT_SYNCHRONIZED_VALUE)
                {
                    pendingSync.insert(syncKeyOf(*it));
                }

                //Finally, set the timing/dirtiness for the next interval
                it->isdirty = false;
                it->send_interval.Reset();
                it->min_interval.Reset();
            }
        }

        // Pass 2: sync packets go out only after every data packet of the tick, with the fault
        // injection of their sync address (roadmap R3)
        {
            std::set<syncKey> now;
            std::set<quint16> counted;
            for (const auto & key : pendingSync)
            {
                const quint16 address = std::get<0>(key);
                const SyncFault & fault = syncFaultOf(address);
                if (fault.suspended || fault.rateHz > 0 || syncSentBefore.count(address)) continue;
                // everyN: counted once per tick and address, whatever the number of streams
                if (counted.insert(address).second) ++m_syncFireCount[address];
                if (m_syncFireCount[address] % static_cast<unsigned int>(std::max(1, fault.everyN)) != 0) continue;
                if (fault.delayMs > 0)
                {
                    ttimer due;
                    due.SetInterval(std::chrono::milliseconds(fault.delayMs));
                    m_delayedSync.emplace_back(due, key);
                }
                else
                    now.insert(key);
            }
            sendSynchronization(now);

            // R3.4: delayed sync packets now due
            std::set<syncKey> due;
            for (auto d = m_delayedSync.begin(); d != m_delayedSync.end();)
            {
                if (d->first.Expired())
                {
                    due.insert(d->second);
                    d = m_delayedSync.erase(d);
                }
                else
                    ++d;
            }
            sendSynchronization(due);

            // R3.3: sync at its own rate, independent of the data
            std::set<syncKey> rated;
            for (const auto & [address, fault] : m_syncFaults)
            {
                if (fault.rateHz <= 0 || fault.suspended) continue;
                ttimer & timer = m_syncRateTimers[address];
                if (!timer.Expired()) continue;
                timer.Reset();
                const auto keys = syncKeysOf(address);
                rated.insert(keys.begin(), keys.end());
            }
            sendSynchronization(rated);
        }
    } // Loop

    qDebug() << "sACNSender" << QThread::currentThreadId() << ": Stopping";
}

//Use this to create a universe for a source cid, startcode, etc.
//If it returns true, two parameters are filled in: The data buffer for the values that can
//  be manipulated directly, and the handle to use when calling the rest of these functions.
//Note that a universe number of 0 is invalid.
//Set reserved to be 0 and options to either be 0 or PREVIEW_DATA_OPTION (can be changed later
//  by OptionsPreviewData).
//if ignore_inactivity_logic is set to false (the default for DMX), Tick will handle sending the
//  3 identical packets at the lower frequency that sACN requires.  It sends these packets at
//  send_intervalms intervals (again defaulted for DMX).  Note that even if you are not using the
//  inactivity logic, send_intervalms expiry will trigger a resend of the current universe packet.
//Data on this universe will not be initially sent until marked dirty.
bool CStreamServer::CreateUniverse(
    const CID & source_cid,
    const char * source_name,
    quint8 priority,
    quint16 synchronization,
    quint8 options,
    quint8 start_code,
    quint16 universe,
    quint16 slot_count,
    quint8 *& pslots,
    uint & handle,
    float minimum_send_rate,
    float maximum_send_rate,
    CIPAddr unicastAddress,
    StreamingACNProtocolVersion version)
{
    QMutexLocker locker(&m_writeMutex);
    if (universe == 0) return false;

    // A stream of the same source and universe still sending its Stream_Terminated packets (a stop
    // just before this start) would terminate the new one at the receivers: it is removed now,
    // without its remaining terminations. Any start code: a 0xDD left terminating (stop in
    // per-address mode, start in per-source mode) drops the whole source too
    for (auto & u : m_multiverse)
    {
        if (u.psend && u.number == universe && u.cid == source_cid
            && GetStreamTerminated(u.psend) && u.resume_after_terminate < 0)
            DoDestruction(u.handle);
    }

    //Before we attempt to create the universe, make sure we can create the buffer.
    uint sendsize = slot_count;
    switch (version)
    {
        default:
        case sACNProtocolUnknown: qFatal("Attempting to set unknown protocol version (0x%x)", version); return false;

        case sACNProtocolDraft: sendsize += DRAFT_STREAM_HEADER_SIZE; break;

        case sACNProtocolRelease: sendsize += STREAM_HEADER_SIZE; break;

        case sACNProtocolPathwaySecure:
            sendsize += STREAM_HEADER_SIZE + PathwaySecure::RootLayer::POSTAMBLE_SIZE;
            break;
    }

    quint8 * pbuf = new quint8[sendsize];
    if (!pbuf) return false;
    memset(pbuf, 0, sendsize);

    // Find a slot if we can
    bool foundSpace = false;
    for (unsigned int i = 0; i < m_multiverse.size(); i++)
    {
        if (m_multiverse[i].psend == NULL)
        {
            handle = i;
            foundSpace = true;
            break;
        }
    }

    if (!foundSpace)
    {
        // Allocate a new universe
        struct universe tmp;
        handle = static_cast<uint>(m_multiverse.size());
        m_multiverse.push_back(tmp);
    }

    //Init the state
    m_multiverse[handle].number = universe;
    m_multiverse[handle].handle = handle;
    m_multiverse[handle].start_code = start_code;
    m_multiverse[handle].isdirty = false;
    m_multiverse[handle].suspended = false; // handles are reused
    m_multiverse[handle].auto_resume = false;
    m_multiverse[handle].resume_after_terminate = -1;
    m_multiverse[handle].seq_fault = SequenceFault::None;
    m_multiverse[handle].num_terminates = 0;
    m_multiverse[handle].num_suppress_remaining = 0; // repeats left by the previous stream
    setSendFrequency(handle, minimum_send_rate, maximum_send_rate);
    m_multiverse[handle].version = version;
    m_multiverse[handle].password = QString(); // set by the source after the creation
    m_multiverse[handle].cid = source_cid;

    // Universe Synchronization is only supported by ratified E1.31 (not Draft, not Pathway Secure).
    // Elsewhere the address is forced to 0, otherwise receivers would wait for sync packets never sent.
    if (version != sACNProtocolRelease) synchronization = NOT_SYNCHRONIZED_VALUE;
    m_multiverse[handle].sync_address = synchronization;

    // Force_Synchronization: remember the request, the bit is written by applyForceSync() below
    m_multiverse[handle].force_sync = (options & FORCE_SYCHRONIZATION_OPTION) != 0;
    options &= ~FORCE_SYCHRONIZATION_OPTION;

    CIPAddr addr;
    GetUniverseAddress(universe, addr);

    if (unicastAddress != CIPAddr())
    {
        addr = unicastAddress;
    }

    m_multiverse[handle].sendaddr = addr.ToQHostAddress();

    switch (version)
    {
        case sACNProtocolUnknown: return false;

        case sACNProtocolDraft:
            InitStreamHeaderForDraft(
                pbuf,
                source_cid,
                source_name,
                priority,
                synchronization,
                options,
                start_code,
                universe,
                slot_count);
            break;

        case sACNProtocolRelease:
            InitStreamHeader(
                pbuf,
                source_cid,
                source_name,
                priority,
                synchronization,
                options,
                start_code,
                universe,
                slot_count);
            break;

        case sACNProtocolPathwaySecure:
            PathwaySecure::InitStreamHeader(
                pbuf,
                source_cid,
                source_name,
                priority,
                synchronization,
                options,
                start_code,
                universe,
                slot_count);
            break;
    }

    m_multiverse[handle].psend = pbuf;
    m_multiverse[handle].sendsize = sendsize;
    applyForceSync(m_multiverse[handle]);
    if (version == sACNProtocolDraft)
        pslots = pbuf + DRAFT_STREAM_HEADER_SIZE;
    else
        pslots = pbuf + STREAM_HEADER_SIZE;
    return true;
}

//After you add data to the data buffer, call this to trigger the data send on
//the next Tick boundary.
//Otherwise, the data won't be sent until the inactivity or send_interval time.
void CStreamServer::SetUniverseDirty(uint handle)
{
    QMutexLocker locker(&m_writeMutex);
    m_multiverse[handle].isdirty = true;
}

//In the event that you want to send out a message for a particular
//universe (and start code) in between ticks, call this function.
//This does not affect the dirty bit for the universe, inactivity count,
//etc, and the tick will still operate normally when called.
//This is not thread safe with Tick -- Don't call when Tick is called
void CStreamServer::SendUniverseNow(uint handle)
{
    //Basically, a copy of the sending part of Tick

    universe * puni = &m_multiverse[handle];
    quint8 * pseq = GetPSeq(puni->cid, puni->number);
    SetStreamHeaderSequence(puni->psend, *pseq, puni->version == sACNProtocolDraft);
    (*pseq)++;

    m_sendsock->writeDatagram((char *)puni->psend, puni->sendsize, puni->sendaddr, STREAM_IP_PORT);
}

//Use this to destroy a priority universe.
void CStreamServer::DEBUG_DESTROY_PRIORITY_UNIVERSE(uint handle)
{
    DoDestruction(handle);
}

//Use this to destroy a universe.
//this does invalidate the pslots array that CreateUniverse returned, so do not access
//that memory after or during this call.
//Not Thread Safe -- Don't call when Tick is called
void CStreamServer::DestroyUniverse(uint handle)
{
    if (handle < m_multiverse.size())
    {
        QMutexLocker locker(&m_writeMutex);
        if (m_multiverse[handle].version == sACNProtocolDraft)
        {
            DoDestruction(handle);
        }
        else
        {
            SetStreamTerminated(m_multiverse[handle].psend, true);
            // Send the first Stream_Terminated packet now, not at the next keep-alive (up to
            // ~850 ms later): receivers drop the source when the stop is pressed. The 3 packets go
            // out together, at the maximum rate, on 0x00 and on 0xDD (at the 0xDD keep-alive rate
            // they took up to 2 s). A source restarted meanwhile: see CreateUniverse().
            if (m_multiverse[handle].psend)
            {
                m_multiverse[handle].isdirty = true;
                m_multiverse[handle].num_suppress_remaining = 3;
            }
            m_multiverse[handle].suspended = false; // the Stream_Terminated packets go out
            m_multiverse[handle].auto_resume = false;
            m_multiverse[handle].resume_after_terminate = -1; // a real stop: no resume
        }
    }
}

// Remove a universe immediately, without Stream_Terminated packets (see header)
void CStreamServer::RemoveUniverse(uint handle)
{
    QMutexLocker locker(&m_writeMutex);
    DoDestruction(handle);
}

void CStreamServer::setUniverseSuspended(uint handle, bool suspended)
{
    QMutexLocker locker(&m_writeMutex);
    if (handle >= m_multiverse.size() || !m_multiverse[handle].psend) return;
    universe & u = m_multiverse[handle];
    u.suspended = suspended;
    // An explicit command replaces a timed fault still running: its end must not change the state
    // again (suspendFor resumed the stream, terminateAndResume terminated or suspended it)
    u.auto_resume = false;
    if (u.resume_after_terminate >= 0)
    {
        SetStreamTerminated(u.psend, false);
        u.num_terminates = 0;
        u.resume_after_terminate = -1;
    }
}

bool CStreamServer::isUniverseSuspended(uint handle)
{
    QMutexLocker locker(&m_writeMutex);
    return handle < m_multiverse.size() && m_multiverse[handle].psend && m_multiverse[handle].suspended;
}

void CStreamServer::setKeepAliveRate(uint handle, float hz)
{
    QMutexLocker locker(&m_writeMutex);
    if (handle >= m_multiverse.size() || !m_multiverse[handle].psend || hz <= 0) return;
    typedef std::chrono::microseconds period_t;
    m_multiverse[handle].send_interval.SetInterval(period_t(static_cast<period_t::rep>(period_t::period().den / hz)));
    m_multiverse[handle].send_interval.Reset();
}

void CStreamServer::editUniverse(uint handle, const quint8 * buffer, const std::function<bool()> & edit)
{
    QMutexLocker locker(&m_writeMutex);
    if (handle >= m_multiverse.size() || !m_multiverse[handle].psend || !buffer) return;
    const universe & u = m_multiverse[handle];
    const quint8 * own = u.psend + (u.version == sACNProtocolDraft ? DRAFT_STREAM_HEADER_SIZE : STREAM_HEADER_SIZE);
    if (buffer != own) return; // the handle was reused by another universe
    if (edit()) m_multiverse[handle].isdirty = true;
}

void CStreamServer::suspendFor(uint handle, int ms)
{
    QMutexLocker locker(&m_writeMutex);
    if (handle >= m_multiverse.size() || !m_multiverse[handle].psend) return;
    m_multiverse[handle].suspended = true;
    m_multiverse[handle].auto_resume = true;
    m_multiverse[handle].resume_timer.SetInterval(std::chrono::milliseconds(std::max(0, ms)));
}

void CStreamServer::terminateAndResume(uint handle, int gapMs)
{
    QMutexLocker locker(&m_writeMutex);
    if (handle >= m_multiverse.size() || !m_multiverse[handle].psend) return;
    universe & u = m_multiverse[handle];
    if (u.version == sACNProtocolDraft) return; // no Stream_Terminated in draft sACN
    u.suspended = false;
    u.auto_resume = false;
    u.resume_after_terminate = std::max(0, gapMs);
    SetStreamTerminated(u.psend, true);
    u.isdirty = true; // the 3 packets go out now
}

void CStreamServer::injectSequenceFault(uint handle, SequenceFault fault, int value)
{
    QMutexLocker locker(&m_writeMutex);
    if (handle >= m_multiverse.size() || !m_multiverse[handle].psend) return;
    m_multiverse[handle].seq_fault = fault;
    m_multiverse[handle].seq_fault_value = std::max(1, value);
}

//Perform the logical destruction and cleanup of a universe and its related
//objects.
void CStreamServer::DoDestruction(uint handle)
{
    if ((handle < m_multiverse.size()) && m_multiverse[handle].psend)
    {
        m_multiverse[handle].num_terminates = 0;
        delete[] m_multiverse[handle].psend;
        m_multiverse[handle].psend = NULL;
    }
}

//sets the preview_data bit of the options field
void CStreamServer::OptionsPreviewData(uint handle, bool preview)
{
    QMutexLocker locker(&m_writeMutex);
    if (handle < m_multiverse.size() && m_multiverse[handle].psend)
        SetPreviewData(m_multiverse[handle].psend, preview);
}

//sets the stream_terminated bit of the options field
void CStreamServer::OptionsStreamTerminated(uint handle, bool terminated)
{
    QMutexLocker locker(&m_writeMutex); // header written while the TickLoop may send
    if (handle < m_multiverse.size() && m_multiverse[handle].psend) SetStreamTerminated(m_multiverse[handle].psend, terminated);
}

void CStreamServer::setUniverseName(uint handle, const char * name)
{
    QMutexLocker locker(&m_writeMutex); // header written while the TickLoop may send
    if (handle < m_multiverse.size() && m_multiverse[handle].psend)
    {
        strncpy(
            (char *)m_multiverse[handle].psend + SOURCE_NAME_ADDR,
            name,
            m_multiverse[handle].version == sACNProtocolDraft ? DRAFT_SOURCE_NAME_SIZE : SOURCE_NAME_SIZE);
    }
}

void CStreamServer::setUniversePriority(uint handle, quint8 priority)
{
    QMutexLocker locker(&m_writeMutex); // header written while the TickLoop may send
    if (handle >= m_multiverse.size()) return;
    if (m_multiverse[handle].psend && m_multiverse[handle].version == sACNProtocolDraft)
    {
        m_multiverse[handle].psend[DRAFT_PRIORITY_ADDR] = priority;
    }
    else if (m_multiverse[handle].psend)
    {
        m_multiverse[handle].psend[PRIORITY_ADDR] = priority;
    }
}

void CStreamServer::setSynchronizationAddress(uint handle, quint16 address)
{
    QMutexLocker locker(&m_writeMutex);
    if (handle < m_multiverse.size() && m_multiverse[handle].psend
        && m_multiverse[handle].version == sACNProtocolRelease)
    {
        // 16 bit, network byte order (previously only one byte was written)
        PackBUint16(m_multiverse[handle].psend + SYNC_ADDR, address);
        m_multiverse[handle].sync_address = address;
        // Force_Synchronization is meaningful only while synchronized
        applyForceSync(m_multiverse[handle]);
        m_multiverse[handle].isdirty = true;
    }
}

void CStreamServer::setForceSynchronization(uint handle, bool force)
{
    QMutexLocker locker(&m_writeMutex);
    if (handle < m_multiverse.size() && m_multiverse[handle].psend)
    {
        m_multiverse[handle].force_sync = force;
        applyForceSync(m_multiverse[handle]);
        m_multiverse[handle].isdirty = true;
    }
}

void CStreamServer::applyForceSync(universe & u)
{
    // Ratified E1.31 only: Draft has a different header layout, Pathway Secure has no sync
    if (!u.psend || u.version != sACNProtocolRelease) return;
    SetForceSync(
        u.psend,
        u.force_sync && u.start_code == STARTCODE_DMX && u.sync_address != NOT_SYNCHRONIZED_VALUE);
}

// Send one Universe Synchronization packet per key (sync address, destination), through the
// data socket so that on the wire they follow the data packets of the same tick.
// Every packet carries the server synchronization CID, not the CID of a data source.
// Called from TickLoop with m_writeMutex held.
CStreamServer::syncKey CStreamServer::syncKeyOf(const universe & u) const
{
    // Unicast data -> unicast sync to the same receiver; multicast -> sync universe multicast group
    const QString dest = u.sendaddr.isMulticast() ? QString() : u.sendaddr.toString();
    const QString cid = syncFaultOf(u.sync_address).sourceCid ? CID::CIDIntoQString(u.cid) : QString();
    return syncKey(u.sync_address, dest, cid);
}

std::set<CStreamServer::syncKey> CStreamServer::syncKeysOf(quint16 syncAddress) const
{
    std::set<syncKey> keys;
    for (const auto & u : m_multiverse)
        if (u.psend && !u.suspended && u.sync_address == syncAddress) keys.insert(syncKeyOf(u));
    return keys;
}

const CStreamServer::SyncFault & CStreamServer::syncFaultOf(quint16 syncAddress) const
{
    static const SyncFault none;
    const auto it = m_syncFaults.find(syncAddress);
    return it == m_syncFaults.end() ? none : it->second;
}

void CStreamServer::sendSynchronization(const std::set<syncKey> & keys, bool duplicateAllowed)
{
    std::set<quint16> skipped;
    for (const auto & key : keys)
    {
        const quint16 address = std::get<0>(key);
        auto it = m_syncSenders.find(key);
        if (it == m_syncSenders.end())
        {
            // Dedicated CID, or the CID of the source (fault injection R3.6)
            CID cid = m_syncCid;
            const QString & cidString = std::get<2>(key);
            if (!cidString.isEmpty())
            {
                const auto u = std::find_if(m_multiverse.begin(), m_multiverse.end(), [&](const universe & v) {
                    return v.psend && CID::CIDIntoQString(v.cid) == cidString;
                });
                if (u == m_multiverse.end()) continue; // the source is gone
                cid = u->cid;
            }
            const QString & dest = std::get<1>(key);
            auto * syncSender = new sACNSynchronizationTX(cid, address, m_sendsock, dest.isEmpty() ? QHostAddress() : QHostAddress(dest));
            it = m_syncSenders.emplace(key, syncSender).first;
        }

        // R3.5: sequence jump, once per stream of the address
        const auto skip = m_syncSkip.find(address);
        if (skip != m_syncSkip.end())
        {
            it->second->skipSequence(skip->second);
            skipped.insert(address);
        }

        it->second->sendSynchronizationPacket();
        if (duplicateAllowed && syncFaultOf(address).duplicate) it->second->sendSynchronizationPacket(false);
    }
    for (const auto address : skipped) m_syncSkip.erase(address);
}

void CStreamServer::setSyncFault(quint16 syncAddress, const SyncFault & fault)
{
    QMutexLocker locker(&m_writeMutex);
    SyncFault f = fault;
    f.everyN = std::max(1, f.everyN);
    f.delayMs = std::max(0, f.delayMs);
    if (f.rateHz < 0) f.rateHz = 0;

    // Pending delayed packets of the address are dropped, counters restart
    m_delayedSync.erase(
        std::remove_if(m_delayedSync.begin(), m_delayedSync.end(), [&](const auto & d) { return std::get<0>(d.second) == syncAddress; }),
        m_delayedSync.end());
    m_syncFireCount.erase(syncAddress);
    m_syncRateTimers.erase(syncAddress);

    if (f.isDefault())
    {
        m_syncFaults.erase(syncAddress);
        return;
    }
    m_syncFaults[syncAddress] = f;
    if (f.rateHz > 0)
    {
        ttimer & timer = m_syncRateTimers[syncAddress];
        timer.SetInterval(std::chrono::nanoseconds(static_cast<qint64>(1e9 / f.rateHz)));
    }
}

CStreamServer::SyncFault CStreamServer::syncFault(quint16 syncAddress)
{
    QMutexLocker locker(&m_writeMutex);
    return syncFaultOf(syncAddress);
}

std::map<quint16, CStreamServer::SyncFault> CStreamServer::syncFaults()
{
    QMutexLocker locker(&m_writeMutex);
    return m_syncFaults;
}

void CStreamServer::clearSyncFaults()
{
    QMutexLocker locker(&m_writeMutex);
    m_syncFaults.clear();
    m_syncSkip.clear();
    m_syncFireCount.clear();
    m_syncRateTimers.clear();
    m_delayedSync.clear();
}

void CStreamServer::clearSyncFault(quint16 syncAddress)
{
    clearSyncSkip(syncAddress);
    setSyncFault(syncAddress, SyncFault());
}

void CStreamServer::clearSyncSkip(quint16 syncAddress)
{
    QMutexLocker locker(&m_writeMutex);
    m_syncSkip.erase(syncAddress); // a jump no sync packet used yet
}

void CStreamServer::skipSyncSequence(quint16 syncAddress, quint8 count)
{
    QMutexLocker locker(&m_writeMutex);
    m_syncSkip[syncAddress] = count;
}

void CStreamServer::setSecurePassword(uint handle, const QString & password)
{
    QMutexLocker locker(&m_writeMutex); // read by the TickLoop for each packet
    if (handle < m_multiverse.size()) m_multiverse[handle].password = password;
}

void CStreamServer::setSendFrequency(uint handle, float minimum, float maximum)
{
    if (handle < m_multiverse.size())
    {
        if (maximum <= 0) maximum = E1_11::MAX_REFRESH_RATE_HZ;

        // A keep-alive rate above the maximum rate runs at the maximum rate
        if (minimum <= 0) minimum = E1_11::MIN_REFRESH_RATE_HZ;
        minimum = std::min(minimum, maximum);

        typedef std::chrono::microseconds period_t;
        m_multiverse[handle].send_interval.SetInterval(
            period_t(static_cast<period_t::rep>(period_t::period().den / minimum)));
        m_multiverse[handle].min_interval.SetInterval(
            period_t(static_cast<period_t::rep>(period_t::period().den / maximum)));

        m_multiverse[handle].send_interval.Reset();
        m_multiverse[handle].min_interval.Reset();
    }
}
