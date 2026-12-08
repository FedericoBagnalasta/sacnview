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

#include "multiuniverse.h"
#include "ui_multiuniverse.h"

#include "addmultidialog.h"
#include "configureperchanpriodlg.h"
#include "consts.h"
#include "preferences.h"
#include "sacneffectengine.h"
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QLabel>
#include <QMutableListIterator>
#include <QPointer>
#include <QPushButton>
#include <QSpinBox>

MultiUniverse::MultiUniverse(int firstUniverse, QWidget * parent)
    : QWidget(parent)
    , ui(new Ui::MultiUniverse)
    , m_firstUniverse(firstUniverse)
    , m_timeoutMapper(new QSignalMapper(this))
{
    ui->setupUi(this);

    connect(m_timeoutMapper, &QSignalMapper::mappedInt, this, &MultiUniverse::senderTimedout);
}

MultiUniverse::~MultiUniverse()
{
    for (auto fxEngine : m_fxEngines)
    {
        fxEngine->disconnect();
        fxEngine->deleteLater();
    }
    for (auto sender : m_senders)
    {
        sender->disconnect();
        sender->deleteLater();
    }
}

void MultiUniverse::addSource(
    int universe,
    int min_address,
    int max_address,
    sACNEffectEngine::FxMode mode,
    QString name,
    bool startSending,
    int level,
    qreal rate,
    int priority)
{
    int row = ui->tableWidget->rowCount();
    ui->tableWidget->setRowCount(row + 1);

    CID newCid = CID::CreateCid();
    sACNManager::tSender sender = sACNManager::Instance().getSender(universe, newCid);
    m_senders.append(sender);
    connect(
        sender.data(),
        &sACNSentUniverse::destroyed,
        [this](QObject * obj)
        {
            QMutableListIterator<sACNManager::tSender> i(m_senders);

            while (i.hasNext())
            {
                sACNManager::tSender sender = i.next();
                if (sender.data() == obj) i.remove();
            }
        }); // Remove sender from List when destroyed
    sender->setPerSourcePriority(priority);
    connect(sender.data(), &sACNSentUniverse::sendingTimeout, m_timeoutMapper, QOverload<>::of(&QSignalMapper::map));
    m_timeoutMapper->setMapping(sender.data(), row);

    sACNEffectEngine * fxEngine = new sACNEffectEngine(sender);
    m_fxEngines.append(fxEngine);
    connect(
        fxEngine,
        &sACNEffectEngine::destroyed,
        [this](QObject * obj)
        {
            this->m_fxEngines.removeAll(static_cast<sACNEffectEngine *>(obj));
        }); // Remove fxEngine from List when destroyed

    fxEngine->setEndAddress(max_address - 1);
    fxEngine->setStartAddress(min_address - 1);
    fxEngine->setMode(mode);
    fxEngine->setRate(rate);
    fxEngine->setManualLevel(level);
    fxEngine->run();
    sender->setName(name);
    if (startSending) sender->startSending();

    QCheckBox * enableBox = new QCheckBox(this);
    enableBox->setStyleSheet("margin-left:50%; margin-right:50%;");
    enableBox->setChecked(sender->isSending());
    ui->tableWidget->setCellWidget(row, COL_ENABLED, enableBox);
    m_widgetToFxEngine[enableBox] = fxEngine;
    m_widgetToSender[enableBox] = sender.data();
    connect(enableBox, &QCheckBox::toggled, this, &MultiUniverse::enableChanged);
    connect(enableBox, &QObject::destroyed, this, &MultiUniverse::removeWidgetFromIndex);

    QSpinBox * sb = new QSpinBox(this);
    sb->setMinimum(MIN_SACN_UNIVERSE);
    sb->setMaximum(MAX_SACN_UNIVERSE);
    sb->setValue(sender->universe());
    sb->setWrapping(true);
    ui->tableWidget->setCellWidget(row, COL_UNIVERSE, sb);
    m_widgetToFxEngine[sb] = fxEngine;
    m_widgetToSender[sb] = sender.data();
    connect(sb, QOverload<int>::of(&QSpinBox::valueChanged), this, &MultiUniverse::universeChanged);
    connect(sb, &QObject::destroyed, this, &MultiUniverse::removeWidgetFromIndex);

    sb = new QSpinBox(this);
    sb->setMinimum(MIN_DMX_ADDRESS);
    sb->setMaximum(MAX_DMX_ADDRESS);
    sb->setValue(min_address);
    sb->setWrapping(true);
    ui->tableWidget->setCellWidget(row, COL_STARTADDR, sb);
    m_widgetToFxEngine[sb] = fxEngine;
    m_widgetToSender[sb] = sender.data();
    connect(sb, QOverload<int>::of(&QSpinBox::valueChanged), this, &MultiUniverse::startChanged);
    connect(sb, &QObject::destroyed, this, &MultiUniverse::removeWidgetFromIndex);

    sb = new QSpinBox(this);
    sb->setMinimum(MIN_DMX_ADDRESS);
    sb->setMaximum(MAX_DMX_ADDRESS);
    sb->setValue(max_address);
    sb->setWrapping(true);
    ui->tableWidget->setCellWidget(row, COL_ENDADDR, sb);
    m_widgetToFxEngine[sb] = fxEngine;
    m_widgetToSender[sb] = sender.data();
    connect(sb, QOverload<int>::of(&QSpinBox::valueChanged), this, &MultiUniverse::endChanged);
    connect(sb, &QObject::destroyed, this, &MultiUniverse::removeWidgetFromIndex);

    sb = new QSpinBox(this);
    sb->setMinimum(MIN_SACN_PRIORITY);
    sb->setMaximum(Preferences::GetTxMaxUiPriority());
    sb->setValue(priority);
    sb->setValue(sender->perSourcePriority());
    sb->setWrapping(true);
    ui->tableWidget->setCellWidget(row, COL_PRIORITY, sb);
    connect(sb, QOverload<int>::of(&QSpinBox::valueChanged), this, &MultiUniverse::priorityChanged);
    m_widgetToFxEngine[sb] = fxEngine;
    m_widgetToSender[sb] = sender.data();

    // Priority mode (roadmap R4.1): can change while transmitting, with the handover of sACNSentUniverse
    QComboBox * modeBox = new QComboBox(this);
    modeBox->addItem(tr("Per-Source"));
    modeBox->addItem(tr("Per-Address"));
    modeBox->setCurrentIndex(static_cast<int>(sender->priorityMode()));
    modeBox->setToolTip(tr("Per-Address sends per-address priorities (start code 0xDD) as well"));
    ui->tableWidget->setCellWidget(row, COL_PRIOMODE, modeBox);
    m_widgetToFxEngine[modeBox] = fxEngine;
    m_widgetToSender[modeBox] = sender.data();
    connect(modeBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &MultiUniverse::priorityModeChanged);
    connect(modeBox, &QObject::destroyed, this, &MultiUniverse::removeWidgetFromIndex);

    // Per-address priorities, the same editor as the Transmit window; sent in Per-Address mode
    QPushButton * papButton = new QPushButton(tr("Edit..."), this);
    papButton->setToolTip(tr("Per-address priorities, sent only in Per-Address mode (also while transmitting)"));
    ui->tableWidget->setCellWidget(row, COL_PAP, papButton);
    m_widgetToFxEngine[papButton] = fxEngine;
    m_widgetToSender[papButton] = sender.data();
    connect(papButton, &QPushButton::clicked, this, &MultiUniverse::editPerAddressPriorities);
    connect(papButton, &QObject::destroyed, this, &MultiUniverse::removeWidgetFromIndex);

    // E1.31 Universe Synchronization address, 0 = not synchronized
    sb = new QSpinBox(this);
    sb->setMinimum(NOT_SYNCHRONIZED_VALUE);
    sb->setMaximum(MAX_SACN_UNIVERSE);
    sb->setSpecialValueText(tr("Off"));
    // Applied when the value is complete, not at every digit typed (it may change while sending)
    sb->setKeyboardTracking(false);
    sb->setValue(sender->synchronization());
    sb->setToolTip(tr("Universe on which synchronization packets are sent (Off = not synchronized)"));
    ui->tableWidget->setCellWidget(row, COL_SYNC, sb);
    m_widgetToFxEngine[sb] = fxEngine;
    m_widgetToSender[sb] = sender.data();
    connect(sb, QOverload<int>::of(&QSpinBox::valueChanged), this, &MultiUniverse::syncChanged);
    connect(sb, &QObject::destroyed, this, &MultiUniverse::removeWidgetFromIndex);

    // Force_Synchronization bit, sent only while synchronized; can change while transmitting
    QCheckBox * forceBox = new QCheckBox(this);
    forceBox->setStyleSheet("margin-left:50%; margin-right:50%;");
    forceBox->setChecked(sender->forceSync());
    forceBox->setToolTip(
        tr("Force_Synchronization bit, sent only with a Sync Universe.\n"
           "Off: if sync packets stop, receivers hold until synchronization resumes.\n"
           "On: if sync packets stop, receivers apply new data immediately."));
    ui->tableWidget->setCellWidget(row, COL_FORCESYNC, forceBox);
    m_widgetToFxEngine[forceBox] = fxEngine;
    m_widgetToSender[forceBox] = sender.data();
    connect(forceBox, &QCheckBox::toggled, this, &MultiUniverse::forceSyncChanged);
    connect(forceBox, &QObject::destroyed, this, &MultiUniverse::removeWidgetFromIndex);

    QComboBox * cb = new QComboBox(this);
    cb->addItems(sACNEffectEngine::FxModeDescriptions());
    cb->setCurrentIndex((int)mode);
    ui->tableWidget->setCellWidget(row, COL_EFFECT, cb);
    ui->tableWidget->setColumnWidth(COL_EFFECT, std::max(ui->tableWidget->columnWidth(COL_EFFECT), cb->width()));
    m_widgetToFxEngine[cb] = fxEngine;
    m_widgetToSender[cb] = sender.data();

    connect(cb, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &MultiUniverse::fxChanged);
    connect(cb, &QObject::destroyed, this, &MultiUniverse::removeWidgetFromIndex);

    if (mode == sACNEffectEngine::FxManual)
        setupControl(row, mode, level);
    else
        setupControl(row, mode, rate);

    QTableWidgetItem * item = new QTableWidgetItem(sender->name());
    ui->tableWidget->setItem(row, COL_NAME, item);
}

void MultiUniverse::closeEvent(QCloseEvent * event)
{
    QWidget::closeEvent(event);
    if (event->isAccepted())
    {
        ui->tableWidget->clear();
    }
}

void MultiUniverse::on_btnAddRow_pressed()
{
    int nextUniverse = m_firstUniverse;
    if (m_senders.count() > 0) nextUniverse = m_senders.last()->universe() + 1;

    QString name = Preferences::Instance().GetDefaultTransmitName();
    QString postfix = tr("_%1").arg(nextUniverse);
    name = name + postfix;
    name.truncate(MAX_SOURCE_NAME_LEN - postfix.length());

    addSource(nextUniverse, MIN_DMX_ADDRESS, MAX_DMX_ADDRESS, sACNEffectEngine::FxManual, name, false);
}

void MultiUniverse::removeWidgetFromIndex(QObject * o)
{
    QWidget * w = dynamic_cast<QWidget *>(o);
    m_widgetToFxEngine.remove(w);
    m_widgetToSender.remove(w);
}

void MultiUniverse::on_btnRemoveRow_pressed()
{
    int row = ui->tableWidget->currentRow();
    if (row == -1) return;
    ui->tableWidget->removeRow(row);
    if (m_fxEngines.count() > row) m_fxEngines[row]->deleteLater();
}

void MultiUniverse::universeChanged(int value)
{
    QWidget * w = dynamic_cast<QWidget *>(sender());
    if (m_widgetToSender.contains(w))
    {
        sACNSentUniverse * u = m_widgetToSender.value(w);
        u->setUniverse(value);
    }
}

void MultiUniverse::priorityChanged(int value)
{
    QWidget * w = dynamic_cast<QWidget *>(sender());
    if (m_widgetToSender.contains(w))
    {
        sACNSentUniverse * u = m_widgetToSender.value(w);
        u->setPerSourcePriority(value);
    }
}

void MultiUniverse::syncChanged(int value)
{
    QWidget * w = dynamic_cast<QWidget *>(sender());
    if (m_widgetToSender.contains(w))
    {
        sACNSentUniverse * u = m_widgetToSender.value(w);
        u->setSynchronization(static_cast<quint16>(value));
    }
}

void MultiUniverse::forceSyncChanged(bool force)
{
    QWidget * w = dynamic_cast<QWidget *>(sender());
    if (m_widgetToSender.contains(w))
    {
        sACNSentUniverse * u = m_widgetToSender.value(w);
        u->setForceSync(force);
    }
}

void MultiUniverse::priorityModeChanged(int index)
{
    QWidget * w = dynamic_cast<QWidget *>(sender());
    if (m_widgetToSender.contains(w))
    {
        sACNSentUniverse * u = m_widgetToSender.value(w);
        u->setPriorityMode(index == static_cast<int>(PriorityMode::PER_ADDRESS) ? PriorityMode::PER_ADDRESS : PriorityMode::PER_SOURCE);
    }
}

void MultiUniverse::editPerAddressPriorities()
{
    QWidget * w = dynamic_cast<QWidget *>(sender());
    if (!m_widgetToSender.contains(w)) return;
    QPointer<sACNSentUniverse> u = m_widgetToSender.value(w);

    std::array<quint8, MAX_DMX_ADDRESS> values = u->perChannelPriorities();
    ConfigurePerChanPrioDlg dialog(this);
    dialog.setWindowTitle(tr("Per address priority universe %1").arg(u->universe()));
    dialog.setData(values.data());
    if (dialog.exec() != QDialog::Accepted || !u) return;
    // Sent at once in Per-Address mode, kept for later otherwise
    u->setPerChannelPriorities(dialog.data());
}

void MultiUniverse::startChanged(int value)
{
    QWidget * w = dynamic_cast<QWidget *>(sender());
    if (m_widgetToFxEngine.contains(w))
    {
        sACNEffectEngine * e = m_widgetToFxEngine.value(w);
        e->setStartAddress(value - 1);
    }
}

void MultiUniverse::endChanged(int value)
{
    QWidget * w = dynamic_cast<QWidget *>(sender());
    if (m_widgetToFxEngine.contains(w))
    {
        sACNEffectEngine * e = m_widgetToFxEngine.value(w);
        e->setEndAddress(value - 1);
    }
}

void MultiUniverse::fxChanged(int value)
{
    QWidget * w = dynamic_cast<QWidget *>(sender());
    if (m_widgetToFxEngine.contains(w))
    {
        sACNEffectEngine * e = m_widgetToFxEngine.value(w);
        e->setMode((sACNEffectEngine::FxMode)value);

        const auto index = static_cast<int>(m_fxEngines.indexOf(e));

        setupControl(index, (sACNEffectEngine::FxMode)value, 0);
    }
}

void MultiUniverse::enableChanged(bool enable)
{
    QWidget * w = dynamic_cast<QWidget *>(sender());
    if (m_widgetToSender.contains(w))
    {
        sACNSentUniverse * u = m_widgetToSender.value(w);

        if (enable)
            u->startSending();
        else
            u->stopSending();
    }
}

void MultiUniverse::setupControl(int row, sACNEffectEngine::FxMode mode, int value)
{
    // Clean up, if needed
    ui->tableWidget->setCellWidget(row, COL_CONTROL, Q_NULLPTR);
    if (ui->tableWidget->item(row, COL_CONTROL))
    {
        delete ui->tableWidget->item(row, COL_CONTROL);
        ui->tableWidget->setItem(row, COL_CONTROL, Q_NULLPTR);
    }

    switch (mode)
    {
        case sACNEffectEngine::FxManual:
        {
            QWidget * controlWidget = new QWidget(this);
            QLabel * controlLabel = new QLabel(Preferences::Instance().GetFormattedValue(value), controlWidget);
            QSlider * slider = new QSlider(Qt::Horizontal, controlWidget);
            slider->setMinimum(MIN_SACN_LEVEL);
            slider->setMaximum(MAX_SACN_LEVEL);
            slider->setValue(value);
            m_widgetToLevelLabel[slider] = controlLabel;
            QHBoxLayout * controlLayout = new QHBoxLayout();
            controlLayout->setContentsMargins(0, 0, 0, 0);
            controlLayout->addWidget(controlLabel);
            controlLayout->addWidget(slider);
            controlWidget->setLayout(controlLayout);
            ui->tableWidget->setCellWidget(row, COL_CONTROL, controlWidget);
            m_widgetToFxEngine[slider] = m_fxEngines[row];
            m_widgetToSender[slider] = m_senders[row].data();
            connect(slider, &QSlider::valueChanged, this, &MultiUniverse::controlSliderMoved);
            connect(slider, &QObject::destroyed, this, &MultiUniverse::removeWidgetFromIndex);
        }
        break;
        case sACNEffectEngine::FxChaseSnap:
        {
            QWidget * w = dynamic_cast<QWidget *>(sender());
            if (m_widgetToFxEngine.contains(w))
            {
                sACNEffectEngine * e = m_widgetToFxEngine.value(w);
                e->setManualLevel(255);
            }
        }
            Q_FALLTHROUGH();
        case sACNEffectEngine::FxChaseRamp:
        case sACNEffectEngine::FxChaseSine:
        case sACNEffectEngine::FxRamp:
        case sACNEffectEngine::FxInverseRamp:
        case sACNEffectEngine::FxSinewave:
        case sACNEffectEngine::FxVerticalBar:
        case sACNEffectEngine::FxHorizontalBar:
        {
            QWidget * controlWidget = new QWidget(this);
            QLabel * slowerLabel = new QLabel(tr("Slower"), controlWidget);
            QLabel * fasterLabel = new QLabel(tr("Faster"), controlWidget);
            QSlider * slider = new QSlider(Qt::Horizontal, controlWidget);
            slider->setMinimum(1);
            slider->setMaximum(500);
            slider->setValue(m_fxEngines[row]->rate());
            QHBoxLayout * controlLayout = new QHBoxLayout();
            controlLayout->setContentsMargins(0, 0, 0, 0);
            controlLayout->addWidget(slowerLabel);
            controlLayout->addWidget(slider);
            controlLayout->addWidget(fasterLabel);
            controlWidget->setLayout(controlLayout);
            ui->tableWidget->setCellWidget(row, COL_CONTROL, controlWidget);
            m_widgetToFxEngine[slider] = m_fxEngines[row];
            m_widgetToSender[slider] = m_senders[row].data();
            connect(slider, &QSlider::valueChanged, this, &MultiUniverse::controlSliderMoved);
            connect(controlWidget, &QObject::destroyed, this, &MultiUniverse::removeWidgetFromIndex);
        }
        break;
        case sACNEffectEngine::FxDate:
        {
            QComboBox * cb = new QComboBox(this);
            cb->addItem(tr("EU Date Style"));
            cb->addItem(tr("US Date Style"));
            ui->tableWidget->setCellWidget(row, COL_CONTROL, cb);
            m_widgetToFxEngine[cb] = m_fxEngines[row];
            m_widgetToSender[cb] = m_senders[row].data();
            connect(cb, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &MultiUniverse::controlComboChanged);
            connect(cb, &QObject::destroyed, this, &MultiUniverse::removeWidgetFromIndex);
        }
        break;
        case sACNEffectEngine::FxText:
        {
            if (!ui->tableWidget->item(row, COL_CONTROL))
            {
                QTableWidgetItem * item = new QTableWidgetItem(m_fxEngines[row]->text());
                ui->tableWidget->setItem(row, COL_CONTROL, item);
            }
            m_fxEngines[row]->setRate(1);
        }
        break;
        default: break;
    }
}

void MultiUniverse::controlSliderMoved(int value)
{
    QWidget * w = dynamic_cast<QWidget *>(sender());
    if (m_widgetToFxEngine.contains(w))
    {
        sACNEffectEngine * e = m_widgetToFxEngine[w];
        if (e->mode() == sACNEffectEngine::FxManual)
        {
            e->setManualLevel(value);
            m_widgetToLevelLabel[w]->setText(Preferences::Instance().GetFormattedValue(value));
        }
        else
            e->setRate(value);
    }
}

void MultiUniverse::controlComboChanged(int value)
{

    QWidget * w = dynamic_cast<QWidget *>(sender());
    if (m_widgetToFxEngine.contains(w))
    {
        sACNEffectEngine * e = m_widgetToFxEngine[w];

        if (value == 0)
            e->setDateStyle(sACNEffectEngine::dsEU);
        else
            e->setDateStyle(sACNEffectEngine::dsUSA);
    }
}

void MultiUniverse::on_tableWidget_cellChanged(int row, int column)
{
    if (column == COL_NAME)
    {
        if (ui->tableWidget->item(row, column)) m_senders[row]->setName(ui->tableWidget->item(row, column)->text());
    }
    if (column == COL_CONTROL)
    {
        if (ui->tableWidget->item(row, column)) m_fxEngines[row]->setText(ui->tableWidget->item(row, column)->text());
    }
}

void MultiUniverse::senderTimedout(int index)
{
    if (index < ui->tableWidget->rowCount())
    {
        QCheckBox * cb = dynamic_cast<QCheckBox *>(ui->tableWidget->cellWidget(index, 0));

        cb->setChecked(false);
    }
}

void MultiUniverse::on_btnAddMulti_clicked()
{
    AddMultiDialog d(this);
    int result = d.exec();

    if (result != QDialog::Accepted) return;

    for (int i = 0; i < d.universeCount(); i++)
    {
        QString name = Preferences::Instance().GetDefaultTransmitName();
        QString postfix = tr("_%1").arg(d.startUniverse() + i);
        name = name + postfix;
        name.truncate(MAX_SOURCE_NAME_LEN - postfix.length());
        addSource(
            d.startUniverse() + i,
            d.startAddress(),
            d.endAddress(),
            d.mode(),
            name,
            d.startNow(),
            d.level(),
            d.rate(),
            d.priority());
    }
}
