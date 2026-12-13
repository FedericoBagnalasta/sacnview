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

// Receiver test suite (roadmap R2.5, docs/test-ricevitore.md): scenarios with a category and the
// receiver functions they need, loaded from the built-in library (":/testsuite") or a folder.

#include "scenario.h"
#include "scenariorunner.h"

#include <QString>
#include <QStringList>

#include <vector>

struct SuiteTest
{
    QString file; // path (":/testsuite/..." for the built-in library)
    Scenario scenario;
};

namespace TestSuite
{
    // Built-in library
    inline const QString kBuiltIn = QStringLiteral(":/testsuite");

    // Every *.json of directory, sorted by file name; files that do not parse go to errors
    // ("file: message"). A scenario without category gets defaultCategory.
    std::vector<SuiteTest> load(const QString & directory, const QString & defaultCategory, QStringList & errors);

    // Folder of the scenarios in Documents (sACNView/Scenarios), created if missing, with a copy of
    // the built-in library in its "Library" subfolder (files missing there are copied again).
    // Empty if it cannot be created.
    QString scenariosFolder();
    QString libraryFolder();

    // Folder where the scenario file dialogs open: the last one used, else the library copy
    QString lastFolder();
    void setLastFolder(const QString & fileOrFolder);

    // Requirements of the test the device does not have (empty: the test can run)
    QStringList missing(const Scenario & scenario, const QStringList & deviceFunctions);

    // "htp" -> "HTP merge"
    QString functionName(const QString & function);

    // Outcome of a test from the results of its run
    enum class Outcome
    {
        Passed, // every evaluated expect and every answered check passed
        Failed, // at least one failed
        NotVerified, // nothing evaluated (all skipped)
        Stopped // aborted
    };
    Outcome outcome(const std::vector<ScenarioStepResult> & results, bool aborted);
    QString outcomeName(Outcome outcome);
} // namespace TestSuite
