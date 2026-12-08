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

#include "scenario.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QUuid>

#include <algorithm>

namespace
{
    constexpr int kMaxUniverse = 63999;
    // Per-address priorities: 201-255 are invalid in E1.31, allowed on purpose (fault injection R4.2)
    constexpr int kMaxPapValue = 255;
    // Source priority: 201-255 are not valid in E1.31, accepted for the tests (roadmap R5.7)
    constexpr int kMaxSourcePriority = 255;

    // Names of CStreamServer::SequenceFault, in order (index 0 = None)
    const QStringList kSequenceFaults = {QString(), "drop", "jump", "duplicate", "old", "reset"};

    QString typeName(ScenarioStep::Type type)
    {
        switch (type)
        {
            case ScenarioStep::Type::Start: return QStringLiteral("start");
            case ScenarioStep::Type::Stop: return QStringLiteral("stop");
            case ScenarioStep::Type::Levels: return QStringLiteral("levels");
            case ScenarioStep::Type::Priority: return QStringLiteral("priority");
            case ScenarioStep::Type::Pap: return QStringLiteral("pap");
            case ScenarioStep::Type::PriorityMode: return QStringLiteral("priorityMode");
            case ScenarioStep::Type::Sync: return QStringLiteral("sync");
            case ScenarioStep::Type::ForceSync: return QStringLiteral("forceSync");
            case ScenarioStep::Type::Preview: return QStringLiteral("preview");
            case ScenarioStep::Type::PapSuspend: return QStringLiteral("papSuspend");
            case ScenarioStep::Type::DmxSuspend: return QStringLiteral("dmxSuspend");
            case ScenarioStep::Type::Pause: return QStringLiteral("pause");
            case ScenarioStep::Type::TerminateResume: return QStringLiteral("terminateResume");
            case ScenarioStep::Type::Sequence: return QStringLiteral("sequence");
            case ScenarioStep::Type::SyncFault: return QStringLiteral("syncFault");
            case ScenarioStep::Type::SyncSkip: return QStringLiteral("syncSkip");
            case ScenarioStep::Type::SyncMaster: return QStringLiteral("syncMaster");
            case ScenarioStep::Type::Expect: return QStringLiteral("expect");
            case ScenarioStep::Type::Check: return QStringLiteral("check");
            case ScenarioStep::Type::Note: return QStringLiteral("note");
        }
        return {};
    }

    QString modeName(PriorityMode mode)
    {
        return mode == PriorityMode::PER_ADDRESS ? QStringLiteral("perAddress") : QStringLiteral("perSource");
    }

    QString rangeText(quint16 first, quint16 last)
    {
        return first == last ? QString::number(first) : QStringLiteral("%1-%2").arg(first).arg(last);
    }

    // Reads JSON values with range checks; the first error wins
    class Reader
    {
    public:

        QString error;
        bool ok() const { return error.isEmpty(); }

        void fail(const QString & where, const QString & what)
        {
            if (error.isEmpty()) error = where.isEmpty() ? what : QStringLiteral("%1: %2").arg(where, what);
        }

        void checkKeys(const QJsonObject & o, const QString & where, const QStringList & allowed)
        {
            for (auto it = o.begin(); it != o.end(); ++it)
                if (!allowed.contains(it.key())) fail(where, QStringLiteral("unknown key \"%1\"").arg(it.key()));
        }

        int integer(const QJsonObject & o, const QString & key, const QString & where, int min, int max, int def, bool required = false)
        {
            if (!o.contains(key))
            {
                if (required) fail(where, QStringLiteral("\"%1\" is missing").arg(key));
                return def;
            }
            const QJsonValue v = o.value(key);
            const double d = v.toDouble(-1e300);
            if (!v.isDouble() || d != static_cast<double>(static_cast<qint64>(d)))
            {
                fail(where, QStringLiteral("\"%1\" must be an integer").arg(key));
                return def;
            }
            if (d < min || d > max)
            {
                fail(where, QStringLiteral("\"%1\" must be between %2 and %3").arg(key).arg(min).arg(max));
                return def;
            }
            return static_cast<int>(d);
        }

        double number(const QJsonObject & o, const QString & key, const QString & where, double min, double max, double def, bool required = false)
        {
            if (!o.contains(key))
            {
                if (required) fail(where, QStringLiteral("\"%1\" is missing").arg(key));
                return def;
            }
            if (!o.value(key).isDouble())
            {
                fail(where, QStringLiteral("\"%1\" must be a number").arg(key));
                return def;
            }
            const double d = o.value(key).toDouble();
            if (d < min || d > max)
            {
                fail(where, QStringLiteral("\"%1\" must be between %2 and %3").arg(key).arg(min).arg(max));
                return def;
            }
            return d;
        }

        bool boolean(const QJsonObject & o, const QString & key, const QString & where, bool def, bool required = false)
        {
            if (!o.contains(key))
            {
                if (required) fail(where, QStringLiteral("\"%1\" is missing").arg(key));
                return def;
            }
            if (!o.value(key).isBool())
            {
                fail(where, QStringLiteral("\"%1\" must be true or false").arg(key));
                return def;
            }
            return o.value(key).toBool();
        }

        QString string(const QJsonObject & o, const QString & key, const QString & where, const QString & def = {})
        {
            if (!o.contains(key)) return def;
            if (!o.value(key).isString())
            {
                fail(where, QStringLiteral("\"%1\" must be a string").arg(key));
                return def;
            }
            return o.value(key).toString();
        }

        PriorityMode mode(const QJsonObject & o, const QString & key, const QString & where, PriorityMode def, bool required = false)
        {
            if (!o.contains(key) && !required) return def;
            const QString s = string(o, key, where);
            if (s == QLatin1String("perSource")) return PriorityMode::PER_SOURCE;
            if (s == QLatin1String("perAddress")) return PriorityMode::PER_ADDRESS;
            fail(where, QStringLiteral("\"%1\" must be \"perSource\" or \"perAddress\"").arg(key));
            return def;
        }

        // "range": [first, last] or "address": n; both absent: 1-512
        void range(const QJsonObject & o, const QString & where, quint16 & first, quint16 & last)
        {
            first = 1;
            last = MAX_DMX_ADDRESS;
            if (o.contains(QStringLiteral("range")) && o.contains(QStringLiteral("address")))
            {
                fail(where, QStringLiteral("use \"range\" or \"address\", not both"));
                return;
            }
            if (o.contains(QStringLiteral("address")))
            {
                first = last = static_cast<quint16>(integer(o, QStringLiteral("address"), where, 1, MAX_DMX_ADDRESS, 1));
                return;
            }
            if (!o.contains(QStringLiteral("range"))) return;
            const QJsonArray a = o.value(QStringLiteral("range")).toArray();
            if (!o.value(QStringLiteral("range")).isArray() || a.size() != 2 || !a[0].isDouble() || !a[1].isDouble())
            {
                fail(where, QStringLiteral("\"range\" must be [first, last]"));
                return;
            }
            const int f = a[0].toInt(-1);
            const int l = a[1].toInt(-1);
            if (f < 1 || l > MAX_DMX_ADDRESS || f > l || a[0].toDouble() != f || a[1].toDouble() != l)
            {
                fail(where, QStringLiteral("\"range\" must be [first, last] with 1 <= first <= last <= 512"));
                return;
            }
            first = static_cast<quint16>(f);
            last = static_cast<quint16>(l);
        }
    };

    QJsonValue rangeJson(quint16 first, quint16 last)
    {
        return QJsonArray{first, last};
    }
} // namespace

QString ScenarioStep::describe() const
{
    const QString who = sources.join(QStringLiteral(", "));
    switch (type)
    {
        case Type::Start: return QStringLiteral("start %1").arg(who);
        case Type::Stop:
            return terminate ? QStringLiteral("stop %1").arg(who) : QStringLiteral("stop %1 (no Stream_Terminated)").arg(who);
        case Type::Levels: return QStringLiteral("levels %1 [%2] = %3").arg(who, rangeText(first, last)).arg(value);
        case Type::Priority: return QStringLiteral("priority %1 = %2").arg(who).arg(value);
        case Type::Pap: return QStringLiteral("pap %1 [%2] = %3").arg(who, rangeText(first, last)).arg(value);
        case Type::PriorityMode: return QStringLiteral("priorityMode %1 = %2").arg(who, modeName(mode));
        case Type::Sync: return QStringLiteral("sync %1 = %2").arg(who).arg(syncAddress);
        case Type::ForceSync: return QStringLiteral("forceSync %1 = %2").arg(who, flag ? QStringLiteral("on") : QStringLiteral("off"));
        case Type::Preview: return QStringLiteral("preview %1 = %2").arg(who, flag ? QStringLiteral("on") : QStringLiteral("off"));
        case Type::PapSuspend: return QStringLiteral("papSuspend %1 = %2").arg(who, flag ? QStringLiteral("on") : QStringLiteral("off"));
        case Type::DmxSuspend: return QStringLiteral("dmxSuspend %1 = %2").arg(who, flag ? QStringLiteral("on") : QStringLiteral("off"));
        case Type::Pause: return QStringLiteral("pause %1 for %2 ms").arg(who).arg(value);
        case Type::TerminateResume: return QStringLiteral("terminateResume %1, gap %2 ms").arg(who).arg(value);
        case Type::Sequence: return QStringLiteral("sequence %1: %2 %3").arg(who, kSequenceFaults.value(sequenceFault)).arg(value);
        case Type::SyncFault:
        {
            const CStreamServer::SyncFault & f = syncFault;
            QStringList parts;
            if (f.suspended) parts << QStringLiteral("suspended");
            if (f.everyN > 1) parts << QStringLiteral("1 every %1").arg(f.everyN);
            if (f.rateHz > 0) parts << QStringLiteral("rate %1 Hz").arg(f.rateHz);
            if (f.delayMs > 0) parts << QStringLiteral("delay %1 ms").arg(f.delayMs);
            if (f.beforeData) parts << QStringLiteral("before data");
            if (f.duplicate) parts << QStringLiteral("duplicate");
            if (f.sourceCid) parts << QStringLiteral("source CID");
            return QStringLiteral("syncFault %1: %2").arg(syncAddress).arg(parts.isEmpty() ? QStringLiteral("none") : parts.join(QStringLiteral(", ")));
        }
        case Type::SyncSkip: return QStringLiteral("syncSkip %1 by %2").arg(syncAddress).arg(value);
        case Type::SyncMaster:
            return rate > 0 ? QStringLiteral("syncMaster %1 at %2 Hz%3")
                                  .arg(syncAddress)
                                  .arg(rate)
                                  .arg(destination.isNull() ? QString() : QStringLiteral(" to %1").arg(destination.toString()))
                            : QStringLiteral("syncMaster %1 stop").arg(syncAddress);
        case Type::Check: return QStringLiteral("check: %1").arg(text);
        case Type::Note: return QStringLiteral("note: %1").arg(text);
        case Type::Expect:
        {
            QString s = QStringLiteral("expect U%1 [%2] = %3")
                            .arg(universe)
                            .arg(rangeText(first, last), value < 0 ? QStringLiteral("no source") : QString::number(value));
            if (!winner.isEmpty()) s += QStringLiteral(" from %1").arg(winner);
            return s;
        }
    }
    return {};
}

const ScenarioSource * Scenario::source(const QString & id) const
{
    const int i = sourceIndex(id);
    return i < 0 ? nullptr : &sources[static_cast<size_t>(i)];
}

int Scenario::sourceIndex(const QString & id) const
{
    for (size_t i = 0; i < sources.size(); ++i)
        if (sources[i].id == id) return static_cast<int>(i);
    return -1;
}

QList<quint16> Scenario::expectedUniverses() const
{
    QList<quint16> list;
    for (const auto & step : steps)
        if (step.isExpect() && !list.contains(step.universe)) list.append(step.universe);
    std::sort(list.begin(), list.end());
    return list;
}

bool Scenario::fromJson(const QByteArray & json, Scenario & scenario, QString & error)
{
    scenario = Scenario();
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError)
    {
        error = QStringLiteral("JSON error at offset %1: %2").arg(parseError.offset).arg(parseError.errorString());
        return false;
    }
    if (!doc.isObject())
    {
        error = QStringLiteral("the scenario must be a JSON object");
        return false;
    }

    Reader r;
    const QJsonObject root = doc.object();
    r.checkKeys(root, QString(), {"name", "description", "category", "requires", "receiver", "sources", "steps"});
    scenario.name = r.string(root, QStringLiteral("name"), QString());
    scenario.description = r.string(root, QStringLiteral("description"), QString());
    scenario.category = r.string(root, QStringLiteral("category"), QString());
    if (root.contains(QStringLiteral("requires")))
    {
        const QJsonValue req = root.value(QStringLiteral("requires"));
        if (!req.isArray()) r.fail(QString(), QStringLiteral("\"requires\" must be a list"));
        for (const auto & v : req.toArray())
        {
            const QString name = v.toString();
            if (!kKnownRequirements.contains(name))
                r.fail(QStringLiteral("requires"), QStringLiteral("unknown function \"%1\" (known: %2)").arg(name, kKnownRequirements.join(QStringLiteral(", "))));
            else if (!scenario.requirements.contains(name))
                scenario.requirements << name;
        }
    }

    // Reference receiver
    if (root.contains(QStringLiteral("receiver")))
    {
        const QString where = QStringLiteral("receiver");
        const QJsonObject rx = root.value(where).toObject();
        if (!root.value(where).isObject()) r.fail(where, QStringLiteral("must be an object"));
        r.checkKeys(rx, where, {"merge", "sync", "preroll"});
        const QString merge = r.string(rx, QStringLiteral("merge"), where, QStringLiteral("htp"));
        if (merge == QLatin1String("htp"))
            scenario.merge = Preferences::RxMergeMode::HTP;
        else if (merge == QLatin1String("ltp"))
            scenario.merge = Preferences::RxMergeMode::LTP;
        else
            r.fail(where, QStringLiteral("\"merge\" must be \"htp\" or \"ltp\""));
        scenario.applySync = r.boolean(rx, QStringLiteral("sync"), where, false);
        scenario.prerollMs = r.integer(rx, QStringLiteral("preroll"), where, 0, 60000, scenario.prerollMs);
    }

    // Sources
    const QJsonValue sourcesValue = root.value(QStringLiteral("sources"));
    if (!sourcesValue.isObject() || sourcesValue.toObject().isEmpty())
        r.fail(QString(), QStringLiteral("\"sources\" must be an object with at least one source"));
    const QJsonObject sources = sourcesValue.toObject();
    for (auto it = sources.begin(); it != sources.end() && r.ok(); ++it)
    {
        const QString where = QStringLiteral("source \"%1\"").arg(it.key());
        if (!it.value().isObject())
        {
            r.fail(where, QStringLiteral("must be an object"));
            break;
        }
        const QJsonObject o = it.value().toObject();
        r.checkKeys(o, where, {"name", "universe", "priority", "priorityMode", "pap", "sync", "forceSync", "slotCount", "unicast", "preview", "dmxStartDelay", "papSlotCount", "papRate", "cid"});

        ScenarioSource s;
        s.id = it.key();
        s.name = r.string(o, QStringLiteral("name"), where, s.id);
        s.universe = static_cast<quint16>(r.integer(o, QStringLiteral("universe"), where, 1, kMaxUniverse, 1, true));
        s.priority = static_cast<quint8>(r.integer(o, QStringLiteral("priority"), where, 0, kMaxSourcePriority, DEFAULT_SACN_PRIORITY));
        s.priorityMode = r.mode(o, QStringLiteral("priorityMode"), where, PriorityMode::PER_SOURCE);
        s.pap.fill(s.priority);
        if (o.contains(QStringLiteral("pap")))
        {
            // A number (all addresses) or a list of {"range"|"address", "value"}
            const QJsonValue pap = o.value(QStringLiteral("pap"));
            if (pap.isDouble())
            {
                QJsonObject wrap{{QStringLiteral("value"), pap}};
                s.pap.fill(static_cast<quint8>(r.integer(wrap, QStringLiteral("value"), where + QStringLiteral(" pap"), 0, kMaxPapValue, s.priority)));
            }
            else if (pap.isArray())
            {
                const QJsonArray runs = pap.toArray();
                for (int i = 0; i < runs.size(); ++i)
                {
                    const QString w = QStringLiteral("%1 pap[%2]").arg(where).arg(i);
                    const QJsonObject run = runs[i].toObject();
                    r.checkKeys(run, w, {"range", "address", "value"});
                    quint16 first, last;
                    r.range(run, w, first, last);
                    const int value = r.integer(run, QStringLiteral("value"), w, 0, kMaxPapValue, 0, true);
                    if (r.ok()) std::fill(s.pap.begin() + first - 1, s.pap.begin() + last, static_cast<quint8>(value));
                }
            }
            else
                r.fail(where, QStringLiteral("\"pap\" must be a number or a list of {\"range\", \"value\"}"));
        }
        s.sync = static_cast<quint16>(r.integer(o, QStringLiteral("sync"), where, 0, kMaxUniverse, 0));
        s.forceSync = r.boolean(o, QStringLiteral("forceSync"), where, false);
        s.slotCount = static_cast<quint16>(r.integer(o, QStringLiteral("slotCount"), where, 1, MAX_DMX_ADDRESS, MAX_DMX_ADDRESS));
        const QString unicast = r.string(o, QStringLiteral("unicast"), where);
        if (!unicast.isEmpty())
        {
            s.unicast = QHostAddress(unicast);
            if (s.unicast.isNull() || s.unicast.protocol() != QAbstractSocket::IPv4Protocol)
                r.fail(where, QStringLiteral("\"unicast\" must be an IPv4 address"));
        }
        s.preview = r.boolean(o, QStringLiteral("preview"), where, false);
        s.dmxStartDelay = r.integer(o, QStringLiteral("dmxStartDelay"), where, 0, 10000, 0);
        s.papSlotCount = static_cast<quint16>(r.integer(o, QStringLiteral("papSlotCount"), where, 0, MAX_DMX_ADDRESS, 0));
        s.papRate = r.number(o, QStringLiteral("papRate"), where, 0, 100, 0);
        s.cid = r.string(o, QStringLiteral("cid"), where);
        if (!s.cid.isEmpty())
        {
            const QUuid uuid(s.cid);
            if (uuid.isNull())
                r.fail(where, QStringLiteral("\"cid\" must be a UUID, e.g. 12345678-1234-1234-1234-123456789abc"));
            else
                s.cid = uuid.toString(QUuid::WithoutBraces);
        }
        scenario.sources.push_back(s);
    }

    // Steps
    const QJsonValue stepsValue = root.value(QStringLiteral("steps"));
    if (root.contains(QStringLiteral("steps")) && !stepsValue.isArray())
        r.fail(QString(), QStringLiteral("\"steps\" must be a list"));
    const QJsonArray steps = stepsValue.toArray();
    for (int i = 0; i < steps.size() && r.ok(); ++i)
    {
        const QString where = QStringLiteral("step %1").arg(i + 1);
        if (!steps[i].isObject())
        {
            r.fail(where, QStringLiteral("must be an object"));
            break;
        }
        const QJsonObject o = steps[i].toObject();
        ScenarioStep step;
        step.line = i + 1;
        step.t = r.integer(o, QStringLiteral("t"), where, 0, 24 * 3600 * 1000, 0, true);

        // Operator steps: "check" (the run waits for the answer) and "note"
        if (o.contains(QStringLiteral("check")) || o.contains(QStringLiteral("note")))
        {
            const bool isCheck = o.contains(QStringLiteral("check"));
            if (o.contains(QStringLiteral("do")) || o.contains(QStringLiteral("expect")) || (isCheck && o.contains(QStringLiteral("note"))))
            {
                r.fail(where, QStringLiteral("use only one of \"do\", \"expect\", \"check\", \"note\""));
                break;
            }
            const QString key = isCheck ? QStringLiteral("check") : QStringLiteral("note");
            r.checkKeys(o, where, {"t", key});
            step.type = isCheck ? ScenarioStep::Type::Check : ScenarioStep::Type::Note;
            step.text = r.string(o, key, where).trimmed();
            if (step.text.isEmpty()) r.fail(where, QStringLiteral("\"%1\" must be a non-empty text").arg(key));
            scenario.steps.push_back(step);
            continue;
        }

        const bool isExpect = o.contains(QStringLiteral("expect"));
        if (isExpect == o.contains(QStringLiteral("do")))
        {
            r.fail(where, QStringLiteral("needs either \"do\" or \"expect\""));
            break;
        }

        if (isExpect)
        {
            r.checkKeys(o, where, {"t", "expect"});
            const QJsonObject e = o.value(QStringLiteral("expect")).toObject();
            if (!o.value(QStringLiteral("expect")).isObject()) r.fail(where, QStringLiteral("\"expect\" must be an object"));
            r.checkKeys(e, where, {"universe", "range", "address", "value", "source"});
            step.type = ScenarioStep::Type::Expect;
            step.universe = static_cast<quint16>(r.integer(e, QStringLiteral("universe"), where, 1, kMaxUniverse, 1, true));
            r.range(e, where, step.first, step.last);
            if (e.value(QStringLiteral("value")).isNull() && e.contains(QStringLiteral("value")))
                step.value = -1; // no source
            else
                step.value = r.integer(e, QStringLiteral("value"), where, 0, 255, 0, true);
            step.winner = r.string(e, QStringLiteral("source"), where);
            if (!step.winner.isEmpty() && scenario.sourceIndex(step.winner) < 0)
                r.fail(where, QStringLiteral("unknown source \"%1\"").arg(step.winner));
            if (!step.winner.isEmpty() && step.value < 0)
                r.fail(where, QStringLiteral("\"source\" cannot be used with \"value\": null"));
            scenario.steps.push_back(step);
            continue;
        }

        const QString action = r.string(o, QStringLiteral("do"), where);
        const QStringList actions = {"start", "stop", "levels", "priority", "pap", "priorityMode", "sync", "forceSync", "preview", "papSuspend", "dmxSuspend", "pause", "terminateResume", "sequence", "syncFault", "syncSkip", "syncMaster"};
        const int actionIndex = static_cast<int>(actions.indexOf(action));
        if (actionIndex < 0)
        {
            r.fail(where, QStringLiteral("unknown action \"%1\"").arg(action));
            break;
        }
        step.type = static_cast<ScenarioStep::Type>(actionIndex);

        // "source": "A" or ["A", "B"]; the sync fault injection actions apply to a sync address
        const bool needsSource = step.type < ScenarioStep::Type::SyncFault;
        if (needsSource)
        {
            const QJsonValue who = o.value(QStringLiteral("source"));
            if (who.isString())
                step.sources << who.toString();
            else if (who.isArray())
                for (const auto & v : who.toArray()) step.sources << v.toString();
            if (step.sources.isEmpty() || step.sources.contains(QString()))
                r.fail(where, QStringLiteral("\"source\" must be a source id or a list of ids"));
            for (const auto & id : step.sources)
                if (!id.isEmpty() && scenario.sourceIndex(id) < 0) r.fail(where, QStringLiteral("unknown source \"%1\"").arg(id));
        }

        switch (step.type)
        {
            case ScenarioStep::Type::Start: r.checkKeys(o, where, {"t", "do", "source"}); break;
            case ScenarioStep::Type::Stop:
                r.checkKeys(o, where, {"t", "do", "source", "terminate"});
                step.terminate = r.boolean(o, QStringLiteral("terminate"), where, true);
                break;
            case ScenarioStep::Type::Levels:
                r.checkKeys(o, where, {"t", "do", "source", "range", "address", "value"});
                r.range(o, where, step.first, step.last);
                step.value = r.integer(o, QStringLiteral("value"), where, 0, 255, 0, true);
                break;
            case ScenarioStep::Type::Priority:
                r.checkKeys(o, where, {"t", "do", "source", "value"});
                step.value = r.integer(o, QStringLiteral("value"), where, 0, kMaxSourcePriority, 0, true);
                break;
            case ScenarioStep::Type::Pap:
                r.checkKeys(o, where, {"t", "do", "source", "range", "address", "value"});
                r.range(o, where, step.first, step.last);
                step.value = r.integer(o, QStringLiteral("value"), where, 0, kMaxPapValue, 0, true);
                break;
            case ScenarioStep::Type::PriorityMode:
                r.checkKeys(o, where, {"t", "do", "source", "mode"});
                step.mode = r.mode(o, QStringLiteral("mode"), where, PriorityMode::PER_SOURCE, true);
                break;
            case ScenarioStep::Type::Sync:
                r.checkKeys(o, where, {"t", "do", "source", "address"});
                step.syncAddress = static_cast<quint16>(r.integer(o, QStringLiteral("address"), where, 0, kMaxUniverse, 0, true));
                break;
            case ScenarioStep::Type::ForceSync:
            case ScenarioStep::Type::Preview:
            case ScenarioStep::Type::PapSuspend:
            case ScenarioStep::Type::DmxSuspend:
                r.checkKeys(o, where, {"t", "do", "source", "value"});
                step.flag = r.boolean(o, QStringLiteral("value"), where, false, true);
                break;
            case ScenarioStep::Type::Pause:
                r.checkKeys(o, where, {"t", "do", "source", "ms"});
                step.value = r.integer(o, QStringLiteral("ms"), where, 10, 60000, 0, true);
                break;
            case ScenarioStep::Type::TerminateResume:
                r.checkKeys(o, where, {"t", "do", "source", "gap"});
                step.value = r.integer(o, QStringLiteral("gap"), where, 0, 60000, 0, true);
                break;
            case ScenarioStep::Type::Sequence:
            {
                r.checkKeys(o, where, {"t", "do", "source", "fault", "value"});
                const QString fault = r.string(o, QStringLiteral("fault"), where);
                step.sequenceFault = fault.isEmpty() ? -1 : static_cast<int>(kSequenceFaults.indexOf(fault));
                if (step.sequenceFault <= 0)
                    r.fail(where, QStringLiteral("\"fault\" must be one of drop, jump, duplicate, old, reset"));
                step.value = r.integer(o, QStringLiteral("value"), where, 1, 255, 1);
                break;
            }
            case ScenarioStep::Type::SyncFault:
            {
                r.checkKeys(o, where, {"t", "do", "address", "suspended", "everyN", "rate", "delay", "beforeData", "duplicate", "sourceCid"});
                step.syncAddress = static_cast<quint16>(r.integer(o, QStringLiteral("address"), where, 1, kMaxUniverse, 1, true));
                CStreamServer::SyncFault & f = step.syncFault;
                f.suspended = r.boolean(o, QStringLiteral("suspended"), where, false);
                f.everyN = r.integer(o, QStringLiteral("everyN"), where, 1, 1000, 1);
                f.rateHz = static_cast<float>(r.number(o, QStringLiteral("rate"), where, 0, 1000, 0));
                f.delayMs = r.integer(o, QStringLiteral("delay"), where, 0, 5000, 0);
                f.beforeData = r.boolean(o, QStringLiteral("beforeData"), where, false);
                f.duplicate = r.boolean(o, QStringLiteral("duplicate"), where, false);
                f.sourceCid = r.boolean(o, QStringLiteral("sourceCid"), where, false);
                break;
            }
            case ScenarioStep::Type::SyncSkip:
                r.checkKeys(o, where, {"t", "do", "address", "value"});
                step.syncAddress = static_cast<quint16>(r.integer(o, QStringLiteral("address"), where, 1, kMaxUniverse, 1, true));
                step.value = r.integer(o, QStringLiteral("value"), where, 1, 255, 1, true);
                break;
            case ScenarioStep::Type::SyncMaster:
            {
                r.checkKeys(o, where, {"t", "do", "address", "rate", "unicast"});
                step.syncAddress = static_cast<quint16>(r.integer(o, QStringLiteral("address"), where, 1, kMaxUniverse, 1, true));
                step.rate = r.number(o, QStringLiteral("rate"), where, 0, 1000, 0, true);
                if (step.rate > 0 && step.rate < 0.1) r.fail(where, QStringLiteral("\"rate\" must be 0 (stop) or at least 0.1"));
                const QString unicast = r.string(o, QStringLiteral("unicast"), where);
                if (!unicast.isEmpty())
                {
                    step.destination = QHostAddress(unicast);
                    if (step.destination.isNull() || step.destination.protocol() != QAbstractSocket::IPv4Protocol)
                        r.fail(where, QStringLiteral("\"unicast\" must be an IPv4 address"));
                }
                break;
            }
            case ScenarioStep::Type::Expect: break;
        }
        scenario.steps.push_back(step);
    }

    if (!r.ok())
    {
        error = r.error;
        scenario = Scenario();
        return false;
    }

    std::stable_sort(scenario.steps.begin(), scenario.steps.end(), [](const ScenarioStep & a, const ScenarioStep & b) {
        return a.t < b.t;
    });
    error.clear();
    return true;
}

QByteArray Scenario::toJson() const
{
    QJsonObject root;
    if (!name.isEmpty()) root.insert(QStringLiteral("name"), name);
    if (!description.isEmpty()) root.insert(QStringLiteral("description"), description);
    if (!category.isEmpty()) root.insert(QStringLiteral("category"), category);
    if (!requirements.isEmpty()) root.insert(QStringLiteral("requires"), QJsonArray::fromStringList(requirements));
    root.insert(
        QStringLiteral("receiver"),
        QJsonObject{
            {QStringLiteral("merge"), merge == Preferences::RxMergeMode::LTP ? QStringLiteral("ltp") : QStringLiteral("htp")},
            {QStringLiteral("sync"), applySync},
            {QStringLiteral("preroll"), prerollMs}});

    QJsonObject sourcesJson;
    for (const auto & s : sources)
    {
        QJsonObject o;
        if (s.name != s.id) o.insert(QStringLiteral("name"), s.name);
        o.insert(QStringLiteral("universe"), s.universe);
        o.insert(QStringLiteral("priority"), s.priority);
        if (s.priorityMode != PriorityMode::PER_SOURCE) o.insert(QStringLiteral("priorityMode"), modeName(s.priorityMode));
        // Per-address priorities as runs of equal values that differ from the priority
        QJsonArray runs;
        for (int i = 0; i < MAX_DMX_ADDRESS;)
        {
            int j = i;
            while (j + 1 < MAX_DMX_ADDRESS && s.pap[j + 1] == s.pap[i]) ++j;
            if (s.pap[i] != s.priority)
                runs.append(QJsonObject{{QStringLiteral("range"), rangeJson(i + 1, j + 1)}, {QStringLiteral("value"), s.pap[i]}});
            i = j + 1;
        }
        if (!runs.isEmpty()) o.insert(QStringLiteral("pap"), runs);
        if (s.sync) o.insert(QStringLiteral("sync"), s.sync);
        if (s.forceSync) o.insert(QStringLiteral("forceSync"), true);
        if (s.slotCount != MAX_DMX_ADDRESS) o.insert(QStringLiteral("slotCount"), s.slotCount);
        if (!s.unicast.isNull()) o.insert(QStringLiteral("unicast"), s.unicast.toString());
        if (s.preview) o.insert(QStringLiteral("preview"), true);
        if (s.dmxStartDelay) o.insert(QStringLiteral("dmxStartDelay"), s.dmxStartDelay);
        if (s.papSlotCount) o.insert(QStringLiteral("papSlotCount"), s.papSlotCount);
        if (s.papRate > 0) o.insert(QStringLiteral("papRate"), s.papRate);
        if (!s.cid.isEmpty()) o.insert(QStringLiteral("cid"), s.cid);
        sourcesJson.insert(s.id, o);
    }
    root.insert(QStringLiteral("sources"), sourcesJson);

    QJsonArray stepsJson;
    for (const auto & step : steps)
    {
        QJsonObject o{{QStringLiteral("t"), step.t}};
        const bool fullRange = step.first == 1 && step.last == MAX_DMX_ADDRESS;
        auto putRange = [&](QJsonObject & target) {
            if (fullRange) return;
            if (step.first == step.last)
                target.insert(QStringLiteral("address"), step.first);
            else
                target.insert(QStringLiteral("range"), rangeJson(step.first, step.last));
        };
        if (step.isOperatorStep())
        {
            o.insert(step.type == ScenarioStep::Type::Check ? QStringLiteral("check") : QStringLiteral("note"), step.text);
        }
        else if (step.isExpect())
        {
            QJsonObject e{{QStringLiteral("universe"), step.universe}};
            putRange(e);
            e.insert(QStringLiteral("value"), step.value < 0 ? QJsonValue(QJsonValue::Null) : QJsonValue(step.value));
            if (!step.winner.isEmpty()) e.insert(QStringLiteral("source"), step.winner);
            o.insert(QStringLiteral("expect"), e);
        }
        else
        {
            o.insert(QStringLiteral("do"), typeName(step.type));
            if (!step.sources.isEmpty())
                o.insert(
                    QStringLiteral("source"),
                    step.sources.size() == 1 ? QJsonValue(step.sources.first()) : QJsonValue(QJsonArray::fromStringList(step.sources)));
            switch (step.type)
            {
                case ScenarioStep::Type::Stop:
                    if (!step.terminate) o.insert(QStringLiteral("terminate"), false);
                    break;
                case ScenarioStep::Type::Levels:
                case ScenarioStep::Type::Pap:
                    putRange(o);
                    o.insert(QStringLiteral("value"), step.value);
                    break;
                case ScenarioStep::Type::Priority: o.insert(QStringLiteral("value"), step.value); break;
                case ScenarioStep::Type::PriorityMode: o.insert(QStringLiteral("mode"), modeName(step.mode)); break;
                case ScenarioStep::Type::Sync: o.insert(QStringLiteral("address"), step.syncAddress); break;
                case ScenarioStep::Type::ForceSync:
                case ScenarioStep::Type::Preview:
                case ScenarioStep::Type::PapSuspend:
                case ScenarioStep::Type::DmxSuspend: o.insert(QStringLiteral("value"), step.flag); break;
                case ScenarioStep::Type::Pause: o.insert(QStringLiteral("ms"), step.value); break;
                case ScenarioStep::Type::TerminateResume: o.insert(QStringLiteral("gap"), step.value); break;
                case ScenarioStep::Type::Sequence:
                    o.insert(QStringLiteral("fault"), kSequenceFaults.value(step.sequenceFault));
                    if (step.value > 1) o.insert(QStringLiteral("value"), step.value);
                    break;
                case ScenarioStep::Type::SyncFault:
                {
                    const CStreamServer::SyncFault & f = step.syncFault;
                    o.insert(QStringLiteral("address"), step.syncAddress);
                    if (f.suspended) o.insert(QStringLiteral("suspended"), true);
                    if (f.everyN > 1) o.insert(QStringLiteral("everyN"), f.everyN);
                    if (f.rateHz > 0) o.insert(QStringLiteral("rate"), static_cast<double>(f.rateHz));
                    if (f.delayMs > 0) o.insert(QStringLiteral("delay"), f.delayMs);
                    if (f.beforeData) o.insert(QStringLiteral("beforeData"), true);
                    if (f.duplicate) o.insert(QStringLiteral("duplicate"), true);
                    if (f.sourceCid) o.insert(QStringLiteral("sourceCid"), true);
                    break;
                }
                case ScenarioStep::Type::SyncSkip:
                    o.insert(QStringLiteral("address"), step.syncAddress);
                    o.insert(QStringLiteral("value"), step.value);
                    break;
                case ScenarioStep::Type::SyncMaster:
                    o.insert(QStringLiteral("address"), step.syncAddress);
                    o.insert(QStringLiteral("rate"), step.rate);
                    if (!step.destination.isNull()) o.insert(QStringLiteral("unicast"), step.destination.toString());
                    break;
                default: break;
            }
        }
        stepsJson.append(o);
    }
    root.insert(QStringLiteral("steps"), stepsJson);
    return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

bool Scenario::load(const QString & fileName, Scenario & scenario, QString & error)
{
    QFile file(fileName);
    if (!file.open(QIODevice::ReadOnly))
    {
        error = file.errorString();
        return false;
    }
    return fromJson(file.readAll(), scenario, error);
}

bool Scenario::save(const QString & fileName, QString & error) const
{
    QSaveFile file(fileName);
    if (!file.open(QIODevice::WriteOnly) || file.write(toJson()) < 0 || !file.commit())
    {
        error = file.errorString();
        return false;
    }
    return true;
}

Scenario Scenario::fromConfiguration(
    const std::vector<ScenarioSource> & sources,
    const std::vector<std::array<quint8, MAX_DMX_ADDRESS>> & levels,
    qint64 holdMs)
{
    Scenario scenario;
    scenario.sources = sources;

    QStringList all;
    for (const auto & s : sources) all << s.id;
    if (all.isEmpty()) return scenario;

    ScenarioStep start;
    start.t = 0;
    start.type = ScenarioStep::Type::Start;
    start.sources = all;
    scenario.steps.push_back(start);

    for (size_t i = 0; i < sources.size() && i < levels.size(); ++i)
    {
        const auto & values = levels[i];
        const int count = std::min<int>(sources[i].slotCount, MAX_DMX_ADDRESS);
        for (int a = 0; a < count;)
        {
            int b = a;
            while (b + 1 < count && values[b + 1] == values[a]) ++b;
            if (values[a] != 0) // the levels start at 0
            {
                ScenarioStep step;
                step.t = 0;
                step.type = ScenarioStep::Type::Levels;
                step.sources = QStringList{sources[i].id};
                step.first = static_cast<quint16>(a + 1);
                step.last = static_cast<quint16>(b + 1);
                step.value = values[a];
                scenario.steps.push_back(step);
            }
            a = b + 1;
        }
    }

    ScenarioStep stop;
    stop.t = std::max<qint64>(holdMs, 0);
    stop.type = ScenarioStep::Type::Stop;
    stop.sources = all;
    scenario.steps.push_back(stop);

    for (size_t i = 0; i < scenario.steps.size(); ++i) scenario.steps[i].line = static_cast<int>(i);
    return scenario;
}

const QStringList Scenario::kKnownRequirements = {QStringLiteral("htp"), QStringLiteral("ltp"), QStringLiteral("pap"), QStringLiteral("sync")};

QString Scenario::text(const ScenarioStep & step) const
{
    // "{uN}": universe N of the file, after retarget()
    static const QRegularExpression placeholder(QStringLiteral(R"(\{u(\d+)\})"));
    QString out;
    qsizetype last = 0;
    auto it = placeholder.globalMatch(step.text);
    while (it.hasNext())
    {
        const QRegularExpressionMatch m = it.next();
        out += step.text.mid(last, m.capturedStart() - last);
        out += QString::number(m.captured(1).toInt() + universeOffset);
        last = m.capturedEnd();
    }
    out += step.text.mid(last);
    return out;
}

bool Scenario::retarget(int base, const QHostAddress & unicast, QString & error)
{
    const int offset = base - 1;
    auto shift = [&](int universe) { return universe == 0 ? 0 : universe + offset; };

    // Every universe and sync address must stay valid
    int lowest = kMaxUniverse;
    int highest = 1;
    auto track = [&](int universe) {
        if (universe == 0) return;
        lowest = std::min(lowest, universe);
        highest = std::max(highest, universe);
    };
    for (const auto & s : sources)
    {
        track(s.universe);
        track(s.sync);
    }
    for (const auto & step : steps)
    {
        if (step.isExpect()) track(step.universe);
        switch (step.type)
        {
            case ScenarioStep::Type::Sync:
            case ScenarioStep::Type::SyncFault:
            case ScenarioStep::Type::SyncSkip:
            case ScenarioStep::Type::SyncMaster: track(step.syncAddress); break;
            default: break;
        }
    }
    if (lowest + offset < 1 || highest + offset > kMaxUniverse)
    {
        error = QStringLiteral("universes %1-%2 would become %3-%4, outside 1-%5")
                    .arg(lowest)
                    .arg(highest)
                    .arg(lowest + offset)
                    .arg(highest + offset)
                    .arg(kMaxUniverse);
        return false;
    }

    for (auto & s : sources)
    {
        s.universe = static_cast<quint16>(shift(s.universe));
        s.sync = static_cast<quint16>(shift(s.sync));
        s.unicast = unicast;
    }
    for (auto & step : steps)
    {
        if (step.isExpect()) step.universe = static_cast<quint16>(shift(step.universe));
        switch (step.type)
        {
            case ScenarioStep::Type::Sync:
            case ScenarioStep::Type::SyncFault:
            case ScenarioStep::Type::SyncSkip: step.syncAddress = static_cast<quint16>(shift(step.syncAddress)); break;
            case ScenarioStep::Type::SyncMaster:
                step.syncAddress = static_cast<quint16>(shift(step.syncAddress));
                step.destination = unicast;
                break;
            default: break;
        }
    }
    universeOffset += offset;
    error.clear();
    return true;
}
