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

// Standalone sync master (roadmap R3.1, docs/fault-injection-sync.md): sends Universe
// Synchronization packets at its own rate, with its own CID and socket, without data.

#include "CID.h"
#include "sacnsynchronization.h"

#include <QElapsedTimer>
#include <QHostAddress>
#include <QObject>
#include <QTimer>

#include <memory>

class sACNSyncMaster : public QObject
{
    Q_OBJECT

public:

    explicit sACNSyncMaster(QObject * parent = nullptr);
    ~sACNSyncMaster() override;

    // Applied at once, also while running
    void setAddress(quint16 address);
    quint16 address() const { return m_address; }
    void setRateHz(double rateHz); // 0.1-1000
    double rateHz() const { return m_rateHz; }
    void setDestination(const QHostAddress & destination); // null: multicast of the address
    const QHostAddress & destination() const { return m_destination; }
    void setCID(const CID & cid);
    const CID & cid() const { return m_cid; }

    bool isRunning() const { return m_tx != nullptr; }
    quint32 packetsSent() const { return m_sent; }

public slots:
    void start();
    void stop();

private:

    void send();
    void recreate();
    void newStream();

    QTimer m_timer;
    QElapsedTimer m_clock; // started with the master
    qint64 m_nextNs = 0; // when the next packet is due, on m_clock
    std::unique_ptr<sACNSynchronizationTX> m_tx;
    quint8 m_lastSequence = 0; // of the last stream, which the next one goes on from
    quint16 m_address = 1;
    double m_rateHz = 30;
    QHostAddress m_destination;
    CID m_cid;
    quint32 m_sent = 0;
};
