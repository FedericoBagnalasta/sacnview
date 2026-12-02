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

// Fault injection on Universe Synchronization (roadmap R3, docs/fault-injection-sync.md):
// faults of the transmitted sync per sync address, and a standalone sync master.
// Shown only in advanced test mode (Preferences).

#include "sacnsender.h"

#include <QWidget>

class QCheckBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QTableWidget;
class QTimer;
class sACNSyncMaster;

class SyncFaultWindow : public QWidget
{
    Q_OBJECT

public:

    explicit SyncFaultWindow(QWidget * parent = nullptr);
    ~SyncFaultWindow() override;

    // Summary of a fault, e.g. "suspended, every 3, delay 200 ms"
    static QString describe(const CStreamServer::SyncFault & fault);

private slots:
    void loadAddress();
    void apply();
    void resetAddress();
    void resetAll();
    void skipSequence();
    void refresh();
    void toggleMaster();
    void newMasterCid();

private:

    CStreamServer::SyncFault faultFromControls() const;

    QSpinBox * m_sbAddress;
    QCheckBox * m_cbSuspend;
    QSpinBox * m_sbEveryN;
    QDoubleSpinBox * m_sbRate;
    QSpinBox * m_sbDelay;
    QCheckBox * m_cbBefore;
    QCheckBox * m_cbDuplicate;
    QCheckBox * m_cbSourceCid;
    QSpinBox * m_sbSkip;
    QTableWidget * m_table;

    sACNSyncMaster * m_master;
    QSpinBox * m_sbMasterAddress;
    QDoubleSpinBox * m_sbMasterRate;
    QLineEdit * m_leMasterDest;
    QLabel * m_lblMasterCid;
    QLabel * m_lblMasterStatus;
    QPushButton * m_btnMaster;
    QTimer * m_refresh;
};
