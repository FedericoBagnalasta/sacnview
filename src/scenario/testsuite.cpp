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
#include "testsuite.h"

#include <QDir>
#include <QFileInfo>

namespace TestSuite
{
    std::vector<SuiteTest> load(const QString & directory, const QString & defaultCategory, QStringList & errors)
    {
        std::vector<SuiteTest> tests;
        const QDir dir(directory);
        const QStringList files = dir.entryList({QStringLiteral("*.json")}, QDir::Files, QDir::Name);
        for (const QString & name : files)
        {
            SuiteTest test;
            test.file = dir.filePath(name);
            QString error;
            if (!Scenario::load(test.file, test.scenario, error))
            {
                errors << QStringLiteral("%1: %2").arg(name, error);
                continue;
            }
            if (test.scenario.name.isEmpty()) test.scenario.name = QFileInfo(name).completeBaseName();
            if (test.scenario.category.isEmpty()) test.scenario.category = defaultCategory;
            tests.push_back(test);
        }
        return tests;
    }

    QStringList missing(const Scenario & scenario, const QStringList & deviceFunctions)
    {
        QStringList list;
        for (const QString & f : scenario.requirements)
            if (!deviceFunctions.contains(f)) list << f;
        return list;
    }

    QString functionName(const QString & function)
    {
        if (function == QLatin1String("htp")) return QStringLiteral("HTP merge");
        if (function == QLatin1String("ltp")) return QStringLiteral("LTP merge");
        if (function == QLatin1String("pap")) return QStringLiteral("Per-address priority");
        if (function == QLatin1String("sync")) return QStringLiteral("Universe synchronization");
        return function;
    }

    Outcome outcome(const std::vector<ScenarioStepResult> & results, bool aborted)
    {
        if (aborted) return Outcome::Stopped;
        bool evaluated = false;
        for (const auto & r : results)
        {
            if (!r.expect || r.skipped) continue;
            if (!r.passed) return Outcome::Failed;
            evaluated = true;
        }
        return evaluated ? Outcome::Passed : Outcome::NotVerified;
    }

    QString outcomeName(Outcome outcome)
    {
        switch (outcome)
        {
            case Outcome::Passed: return QStringLiteral("passed");
            case Outcome::Failed: return QStringLiteral("FAILED");
            case Outcome::NotVerified: return QStringLiteral("not verified");
            case Outcome::Stopped: return QStringLiteral("stopped");
        }
        return {};
    }
} // namespace TestSuite
