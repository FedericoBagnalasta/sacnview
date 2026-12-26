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

#include "syncfaultwindow.h"

#include "sacnsyncmaster.h"

#include <QCheckBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

namespace
{
    constexpr int kMaxUniverse = 63999;
}

SyncFaultWindow::SyncFaultWindow(QWidget * parent) : QWidget(parent), m_master(new sACNSyncMaster(this))
{
    setWindowTitle(tr("Sync Fault Injection"));
    // The transmit engine is created in the GUI thread
    CStreamServer::getInstance();

    auto * layout = new QVBoxLayout(this);

    // Faults of the synchronization sent by sACNView's sources
    auto * gbFaults = new QGroupBox(tr("Transmitted synchronization (all sources of the address)"), this);
    auto * form = new QFormLayout();
    m_sbAddress = new QSpinBox(gbFaults);
    m_sbAddress->setRange(1, kMaxUniverse);
    form->addRow(tr("Sync address"), m_sbAddress);
    m_cbSuspend = new QCheckBox(tr("Suspend: no sync packets, data go on"), gbFaults);
    form->addRow(QString(), m_cbSuspend);
    m_sbEveryN = new QSpinBox(gbFaults);
    m_sbEveryN->setRange(1, 1000);
    m_sbEveryN->setSuffix(tr(" data frames"));
    m_sbEveryN->setPrefix(tr("1 sync every "));
    form->addRow(tr("Frequency"), m_sbEveryN);
    m_sbRate = new QDoubleSpinBox(gbFaults);
    m_sbRate->setRange(0, 1000);
    m_sbRate->setDecimals(1);
    m_sbRate->setSuffix(tr(" Hz"));
    m_sbRate->setSpecialValueText(tr("after the data"));
    m_sbRate->setToolTip(tr("Own rate, independent of the data. 0: sync after the data, as normal"));
    form->addRow(tr("Own rate"), m_sbRate);
    m_sbDelay = new QSpinBox(gbFaults);
    m_sbDelay->setRange(0, 5000);
    m_sbDelay->setSuffix(tr(" ms"));
    form->addRow(tr("Delay after the data"), m_sbDelay);
    m_cbBefore = new QCheckBox(tr("Send the sync before the data"), gbFaults);
    form->addRow(QString(), m_cbBefore);
    m_cbDuplicate = new QCheckBox(tr("Duplicate every sync packet (same sequence number)"), gbFaults);
    form->addRow(QString(), m_cbDuplicate);
    m_cbSourceCid = new QCheckBox(tr("Use the CID of each source (one sync stream per source)"), gbFaults);
    form->addRow(QString(), m_cbSourceCid);

    auto * buttons = new QHBoxLayout();
    auto * btnApply = new QPushButton(tr("Apply"), gbFaults);
    auto * btnReset = new QPushButton(tr("Reset Address"), gbFaults);
    auto * btnResetAll = new QPushButton(tr("Reset All"), gbFaults);
    buttons->addWidget(btnApply);
    buttons->addWidget(btnReset);
    buttons->addWidget(btnResetAll);
    buttons->addStretch();
    m_sbSkip = new QSpinBox(gbFaults);
    m_sbSkip->setRange(1, 255);
    m_sbSkip->setPrefix(tr("skip "));
    auto * btnSkip = new QPushButton(tr("Sequence Jump"), gbFaults);
    btnSkip->setToolTip(tr("The next sync packet of the address jumps its sequence number"));
    buttons->addWidget(m_sbSkip);
    buttons->addWidget(btnSkip);

    m_table = new QTableWidget(0, 2, gbFaults);
    m_table->setHorizontalHeaderLabels({tr("Sync address"), tr("Active faults")});
    m_table->horizontalHeader()->setStretchLastSection(true);
    m_table->verticalHeader()->setVisible(false);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);

    auto * faultsLayout = new QVBoxLayout(gbFaults);
    faultsLayout->addLayout(form);
    faultsLayout->addLayout(buttons);
    faultsLayout->addWidget(m_table);
    layout->addWidget(gbFaults);

    // Standalone sync master
    auto * gbMaster = new QGroupBox(tr("Sync master (sync packets only, own CID)"), this);
    auto * masterForm = new QFormLayout(gbMaster);
    m_sbMasterAddress = new QSpinBox(gbMaster);
    m_sbMasterAddress->setRange(1, kMaxUniverse);
    m_sbMasterAddress->setKeyboardTracking(false); // sent live: no sync packets on partial addresses
    masterForm->addRow(tr("Sync address"), m_sbMasterAddress);
    m_sbMasterRate = new QDoubleSpinBox(gbMaster);
    m_sbMasterRate->setRange(0.1, 1000);
    m_sbMasterRate->setKeyboardTracking(false);
    m_sbMasterRate->setDecimals(1);
    m_sbMasterRate->setValue(30);
    m_sbMasterRate->setSuffix(tr(" Hz"));
    masterForm->addRow(tr("Rate"), m_sbMasterRate);
    m_leMasterDest = new QLineEdit(gbMaster);
    m_leMasterDest->setPlaceholderText(tr("multicast"));
    masterForm->addRow(tr("Unicast destination"), m_leMasterDest);
    auto * cidRow = new QHBoxLayout();
    m_lblMasterCid = new QLabel(gbMaster);
    m_lblMasterCid->setTextInteractionFlags(Qt::TextSelectableByMouse);
    auto * btnCid = new QPushButton(tr("New CID"), gbMaster);
    cidRow->addWidget(m_lblMasterCid, 1);
    cidRow->addWidget(btnCid);
    masterForm->addRow(tr("CID"), cidRow);
    auto * masterButtons = new QHBoxLayout();
    m_btnMaster = new QPushButton(tr("Start"), gbMaster);
    m_lblMasterStatus = new QLabel(gbMaster);
    masterButtons->addWidget(m_btnMaster);
    masterButtons->addWidget(m_lblMasterStatus, 1);
    masterForm->addRow(QString(), masterButtons);
    layout->addWidget(gbMaster);

    connect(m_sbAddress, qOverload<int>(&QSpinBox::valueChanged), this, &SyncFaultWindow::loadAddress);
    connect(btnApply, &QPushButton::clicked, this, &SyncFaultWindow::apply);
    connect(btnReset, &QPushButton::clicked, this, &SyncFaultWindow::resetAddress);
    connect(btnResetAll, &QPushButton::clicked, this, &SyncFaultWindow::resetAll);
    connect(btnSkip, &QPushButton::clicked, this, &SyncFaultWindow::skipSequence);
    connect(m_table, &QTableWidget::cellClicked, this, [this](int row, int) {
        if (auto * item = m_table->item(row, 0)) m_sbAddress->setValue(item->text().toInt());
    });
    connect(m_btnMaster, &QPushButton::clicked, this, &SyncFaultWindow::toggleMaster);
    connect(btnCid, &QPushButton::clicked, this, &SyncFaultWindow::newMasterCid);
    connect(m_sbMasterRate, qOverload<double>(&QDoubleSpinBox::valueChanged), m_master, &sACNSyncMaster::setRateHz);
    connect(m_sbMasterAddress, qOverload<int>(&QSpinBox::valueChanged), this, [this](int v) {
        m_master->setAddress(static_cast<quint16>(v));
    });

    m_refresh = new QTimer(this);
    connect(m_refresh, &QTimer::timeout, this, &SyncFaultWindow::refresh);
    m_refresh->start(500);

    m_lblMasterCid->setText(CID::CIDIntoQString(m_master->cid()));
    loadAddress();
    refresh();
}

SyncFaultWindow::~SyncFaultWindow() = default;

QString SyncFaultWindow::describe(const CStreamServer::SyncFault & f)
{
    QStringList parts;
    if (f.suspended) parts << tr("suspended");
    if (f.everyN > 1) parts << tr("1 every %1").arg(f.everyN);
    if (f.rateHz > 0) parts << tr("own rate %1 Hz").arg(f.rateHz);
    if (f.delayMs > 0) parts << tr("delay %1 ms").arg(f.delayMs);
    if (f.beforeData) parts << tr("before the data");
    if (f.duplicate) parts << tr("duplicated");
    if (f.sourceCid) parts << tr("source CID");
    return parts.isEmpty() ? tr("none") : parts.join(QStringLiteral(", "));
}

CStreamServer::SyncFault SyncFaultWindow::faultFromControls() const
{
    CStreamServer::SyncFault f;
    f.suspended = m_cbSuspend->isChecked();
    f.everyN = m_sbEveryN->value();
    f.rateHz = static_cast<float>(m_sbRate->value());
    f.delayMs = m_sbDelay->value();
    f.beforeData = m_cbBefore->isChecked();
    f.duplicate = m_cbDuplicate->isChecked();
    f.sourceCid = m_cbSourceCid->isChecked();
    return f;
}

void SyncFaultWindow::loadAddress()
{
    const auto f = CStreamServer::getInstance()->syncFault(static_cast<quint16>(m_sbAddress->value()));
    m_cbSuspend->setChecked(f.suspended);
    m_sbEveryN->setValue(f.everyN);
    m_sbRate->setValue(f.rateHz);
    m_sbDelay->setValue(f.delayMs);
    m_cbBefore->setChecked(f.beforeData);
    m_cbDuplicate->setChecked(f.duplicate);
    m_cbSourceCid->setChecked(f.sourceCid);
}

void SyncFaultWindow::apply()
{
    CStreamServer::getInstance()->setSyncFault(static_cast<quint16>(m_sbAddress->value()), faultFromControls());
    refresh();
}

void SyncFaultWindow::resetAddress()
{
    CStreamServer::getInstance()->clearSyncFault(static_cast<quint16>(m_sbAddress->value()));
    loadAddress();
    refresh();
}

void SyncFaultWindow::resetAll()
{
    CStreamServer::getInstance()->clearSyncFaults();
    loadAddress();
    refresh();
}

void SyncFaultWindow::skipSequence()
{
    CStreamServer::getInstance()->skipSyncSequence(static_cast<quint16>(m_sbAddress->value()), static_cast<quint8>(m_sbSkip->value()));
}

void SyncFaultWindow::refresh()
{
    const auto faults = CStreamServer::getInstance()->syncFaults();
    m_table->setRowCount(static_cast<int>(faults.size()));
    int row = 0;
    for (const auto & [address, fault] : faults)
    {
        m_table->setItem(row, 0, new QTableWidgetItem(QString::number(address)));
        m_table->setItem(row, 1, new QTableWidgetItem(describe(fault)));
        ++row;
    }

    m_lblMasterStatus->setText(m_master->isRunning() ? tr("Running: %1 packets sent").arg(m_master->packetsSent()) : tr("Stopped"));
}

void SyncFaultWindow::toggleMaster()
{
    if (m_master->isRunning())
    {
        m_master->stop();
        m_btnMaster->setText(tr("Start"));
    }
    else
    {
        const QString dest = m_leMasterDest->text().trimmed();
        const QHostAddress unicast(dest);
        // A mistyped address would be null, i.e. multicast: refuse it instead (empty text = multicast)
        if (!dest.isEmpty() && unicast.protocol() != QAbstractSocket::IPv4Protocol)
        {
            QMessageBox::warning(this, tr("Sync master"), tr("\"%1\" is not a valid IPv4 address (leave it empty for multicast)").arg(dest));
            return;
        }
        m_master->setDestination(unicast);
        m_master->setAddress(static_cast<quint16>(m_sbMasterAddress->value()));
        m_master->setRateHz(m_sbMasterRate->value());
        m_master->start();
        m_btnMaster->setText(tr("Stop"));
    }
    m_leMasterDest->setEnabled(!m_master->isRunning());
    refresh();
}

void SyncFaultWindow::newMasterCid()
{
    m_master->setCID(CID::CreateCid());
    m_lblMasterCid->setText(CID::CIDIntoQString(m_master->cid()));
}
