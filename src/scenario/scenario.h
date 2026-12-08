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

// Multi-source test scenario (roadmap R2, docs/scenari.md): sources, actions at given times and
// expected results, read from / written to JSON.

#include "consts.h"
#include "preferences.h"
#include "sacnsender.h"

#include <QByteArray>
#include <QHostAddress>
#include <QString>
#include <QStringList>

#include <array>
#include <vector>

struct ScenarioSource
{
    QString id; // key in the "sources" object, used by the steps
    QString name; // source name on the network (default: id)
    quint16 universe = 1;
    quint8 priority = 100;
    PriorityMode priorityMode = PriorityMode::PER_SOURCE;
    std::array<quint8, MAX_DMX_ADDRESS> pap = {}; // per-address priorities (default: priority)
    quint16 sync = 0; // synchronization address, 0 = none
    bool forceSync = false;
    quint16 slotCount = MAX_DMX_ADDRESS;
    QHostAddress unicast; // null = multicast
    bool preview = false;
    // Fault injection (R4.2)
    int dmxStartDelay = 0; // ms the 0x00 stream waits at start
    quint16 papSlotCount = 0; // 0 = as slotCount
    double papRate = 0; // 0xDD keep-alive (Hz), 0 = default
    QString cid; // R5.6: fixed CID (e.g. the same in two sources), empty = a new one
};

struct ScenarioStep
{
    enum class Type
    {
        Start,
        Stop,
        Levels,
        Priority,
        Pap,
        PriorityMode,
        Sync,
        ForceSync,
        Preview,
        PapSuspend, // fault injection on the 0xDD / 0x00 streams of a source (R4.2)
        DmxSuspend,
        Pause, // fault injection on a source (R5)
        TerminateResume,
        Sequence,
        SyncFault, // fault injection on the sync of an address (R3), no source
        SyncSkip,
        SyncMaster,
        Expect,
        Check, // manual verification on the device under test (roadmap R2.5): the run waits for the answer
        Note // instruction for the operator, the run goes on
    };

    qint64 t = 0; // ms from the start of the run
    Type type = Type::Expect;
    QStringList sources; // actions: the sources the action applies to, in order
    // Address range, 1-based and inclusive (levels, pap, expect)
    quint16 first = 1;
    quint16 last = MAX_DMX_ADDRESS;
    int value = 0; // levels, priority, pap, pause, terminateResume, sequence, expect (-1 in an expect: no source)
    int sequenceFault = 0; // sequence: CStreamServer::SequenceFault
    bool terminate = true; // stop
    bool flag = false; // forceSync, preview, papSuspend, dmxSuspend
    quint16 syncAddress = 0; // sync, syncFault, syncSkip, syncMaster
    PriorityMode mode = PriorityMode::PER_SOURCE; // priorityMode
    CStreamServer::SyncFault syncFault; // syncFault (all fields: absent keys = no fault)
    double rate = 0; // syncMaster: Hz, 0 = stop
    QHostAddress destination; // syncMaster: null = multicast
    // expect
    quint16 universe = 1;
    QString winner; // optional: id of the source expected to win
    // check, note: text for the operator; "{uN}" stands for universe N of the file (see Scenario::text())
    QString text;
    int line = 0; // index in the "steps" array, for messages

    bool isExpect() const { return type == Type::Expect; }
    bool isOperatorStep() const { return type == Type::Check || type == Type::Note; }
    QString describe() const;
};

struct Scenario
{
    QString name;
    QString description;
    Preferences::RxMergeMode merge = Preferences::RxMergeMode::HTP; // reference receiver
    bool applySync = false; // reference receiver: Universe Synchronization in reception
    int prerollMs = 2000; // reference receiver listening before t = 0
    std::vector<ScenarioSource> sources;
    std::vector<ScenarioStep> steps; // sorted by time, file order kept for equal times
    // Receiver test suite (roadmap R2.5, docs/test-ricevitore.md)
    QString category; // group in the Receiver Test window
    QStringList requirements; // "requires": receiver functions the test needs: htp, ltp, pap, sync (kKnownRequirements)
    int universeOffset = 0; // added by retarget(), used by text()

    const ScenarioSource * source(const QString & id) const;
    int sourceIndex(const QString & id) const;
    qint64 duration() const { return steps.empty() ? 0 : steps.back().t; }
    // Universes the expect steps read
    QList<quint16> expectedUniverses() const;
    // Text of a check or note step, with "{uN}" replaced by universe N + universeOffset
    QString text(const ScenarioStep & step) const;
    // Moves universe 1 of the file to base (every universe and sync address shifts by base - 1) and
    // sends every source and sync master to unicast (null: multicast). False if a universe would
    // leave 1-63999 (scenario unchanged).
    bool retarget(int base, const QHostAddress & unicast, QString & error);
    static const QStringList kKnownRequirements;

    // Parse a scenario. On error returns false and sets error (with the step index if any).
    static bool fromJson(const QByteArray & json, Scenario & scenario, QString & error);
    QByteArray toJson() const;

    static bool load(const QString & fileName, Scenario & scenario, QString & error);
    bool save(const QString & fileName, QString & error) const;

    // Scenario of a source configuration (roadmap R2.4, "Save Transmit windows" in the Scenario
    // window): every source starts at t = 0 with its levels (one levels step per run of equal
    // non-zero values, up to its slot count) and stops after holdMs. levels[i] belongs to sources[i].
    static Scenario fromConfiguration(
        const std::vector<ScenarioSource> & sources,
        const std::vector<std::array<quint8, MAX_DMX_ADDRESS>> & levels,
        qint64 holdMs);
};
