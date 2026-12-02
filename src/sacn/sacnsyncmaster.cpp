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
    if (isRunning()) m_timer.setInterval(static_cast<int>(std::lround(1000.0 / m_rateHz)));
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
    m_timer.start(static_cast<int>(std::lround(1000.0 / m_rateHz)));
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
    m_tx->sendSynchronizationPacket();
    ++m_sent;
}
