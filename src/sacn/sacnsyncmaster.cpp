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
    m_timer.setInterval(pollIntervalMs());
    m_clock.start();
    m_periodSent = 0;
}

int sACNSyncMaster::pollIntervalMs() const
{
    // The timer only has millisecond resolution: it polls at twice the rate (at least every
    // millisecond) and send() emits the packets that are due, so the average rate is the one set
    // (1000 / rate rounded to whole milliseconds would give e.g. 1000 Hz for 700 Hz)
    return std::max(1, static_cast<int>(500.0 / m_rateHz));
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
    if (m_tx) m_tx = std::make_unique<sACNSynchronizationTX>(m_cid, m_address, nullptr, m_destination);
}

void sACNSyncMaster::start()
{
    if (isRunning()) return;
    m_tx = std::make_unique<sACNSynchronizationTX>(m_cid, m_address, nullptr, m_destination);
    m_sent = 0;
    m_periodSent = 0;
    m_clock.start();
    m_timer.start(pollIntervalMs());
    send();
}

void sACNSyncMaster::stop()
{
    m_timer.stop();
    m_tx.reset();
}

void sACNSyncMaster::send()
{
    if (!m_tx) return;
    // Packets due since the start of the period: one at once, then one every 1 / rate
    const auto due = static_cast<quint64>(std::floor(static_cast<double>(m_clock.nsecsElapsed()) * m_rateHz / 1e9)) + 1;
    // A late timer catches up with a few packets at most, then the period restarts
    constexpr quint64 kMaxBurst = 3;
    for (quint64 n = 0; m_periodSent < due && n < kMaxBurst; ++n)
    {
        m_tx->sendSynchronizationPacket();
        ++m_sent;
        ++m_periodSent;
    }
    if (m_periodSent < due)
    {
        m_clock.start();
        m_periodSent = 1;
    }
}
