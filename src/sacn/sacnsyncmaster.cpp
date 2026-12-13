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

#include "sacnsyncmaster.h"

#include <algorithm>
#include <cmath>

sACNSyncMaster::sACNSyncMaster(QObject * parent) : QObject(parent), m_timer(this), m_cid(CID::CreateCid())
{
    m_timer.setTimerType(Qt::PreciseTimer);
    m_timer.setSingleShot(true); // send() arms it for the next packet
    connect(&m_timer, &QTimer::timeout, this, &sACNSyncMaster::send);
}

sACNSyncMaster::~sACNSyncMaster() = default;

void sACNSyncMaster::setAddress(quint16 address)
{
    address = std::clamp<quint16>(address, 1, 63999);
    if (address == m_address) return;
    m_address = address;
    recreate();
}

void sACNSyncMaster::setRateHz(double rateHz)
{
    m_rateHz = std::clamp(rateHz, 0.1, 1000.0);
    if (!isRunning()) return;
    // The new rate counts from now
    m_nextNs = m_clock.nsecsElapsed();
    m_timer.start(0);
}

void sACNSyncMaster::setDestination(const QHostAddress & destination)
{
    if (destination == m_destination) return;
    m_destination = destination;
    recreate();
}

void sACNSyncMaster::setCID(const CID & cid)
{
    if (cid == m_cid) return;
    m_cid = cid;
    recreate();
}

void sACNSyncMaster::recreate()
{
    // A new stream (sequence from the start) with the new identity or destination
    if (m_tx) newStream();
}

void sACNSyncMaster::newStream()
{
    // The sequence goes on from the previous stream: restarting from 1, a receiver that saw the
    // same CID recently would drop the packets as old ones (E1.31 6.7.2)
    const quint8 sequence = m_tx ? m_tx->sequence() : m_lastSequence;
    m_tx = std::make_unique<sACNSynchronizationTX>(m_cid, m_address, nullptr, m_destination);
    if (sequence) m_tx->skipSequence(sequence);
}

void sACNSyncMaster::start()
{
    if (isRunning()) return;
    newStream();
    m_sent = 0;
    m_clock.start();
    m_nextNs = 0;
    send();
}

void sACNSyncMaster::stop()
{
    m_timer.stop();
    if (m_tx) m_lastSequence = m_tx->sequence();
    m_tx.reset();
}

void sACNSyncMaster::send()
{
    if (!m_tx) return;
    // Each packet is due one period after the previous one, not after the (whole-millisecond)
    // timer: the average rate is the one set (a 1000 / rate ms timer gave e.g. 1000 Hz for 700 Hz)
    const qint64 periodNs = std::llround(1e9 / m_rateHz);
    const qint64 now = m_clock.nsecsElapsed();
    // A late timer catches up with a few packets at most, then the timing restarts from now
    constexpr int kMaxBurst = 3;
    for (int n = 0; now >= m_nextNs && n < kMaxBurst; ++n)
    {
        m_tx->sendSynchronizationPacket();
        ++m_sent;
        m_nextNs += periodNs;
    }
    if (now >= m_nextNs) m_nextNs = now + periodNs;
    m_timer.start(static_cast<int>((m_nextNs - now + 999999) / 1000000));
}
