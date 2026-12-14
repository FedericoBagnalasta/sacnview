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
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>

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

    QString scenariosFolder()
    {
        const QString documents = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
        if (documents.isEmpty()) return QString();
        const QString path = QDir(documents).filePath(QStringLiteral("sACNView/Scenarios"));
        return QDir().mkpath(path) ? path : QString();
    }

    QString libraryFolder()
    {
        const QString scenarios = scenariosFolder();
        if (scenarios.isEmpty()) return QString();
        const QDir library(QDir(scenarios).filePath(QStringLiteral("Library")));
        if (!library.exists() && !QDir().mkpath(library.path())) return scenarios;
        // Missing files copied once per session (not at every dialog)
        static bool copied = false;
        if (copied) return library.path();
        copied = true;
        const QDir builtIn(kBuiltIn);
        for (const QString & name : builtIn.entryList({QStringLiteral("*.json")}, QDir::Files, QDir::Name))
        {
            const QString target = library.filePath(name);
            if (QFile::exists(target)) continue;
            // A copy of a resource is read-only: made writable, so the user can change it
            if (QFile::copy(builtIn.filePath(name), target))
                QFile::setPermissions(target, QFile::permissions(target) | QFileDevice::WriteOwner | QFileDevice::WriteUser);
        }
        return library.path();
    }

    QString lastFolder()
    {
        const QString last = QSettings().value(QStringLiteral("Scenario/folder")).toString();
        if (!last.isEmpty() && QDir(last).exists()) return last;
        return libraryFolder();
    }

    void setLastFolder(const QString & fileOrFolder)
    {
        const QFileInfo info(fileOrFolder);
        QSettings().setValue(QStringLiteral("Scenario/folder"), info.isDir() ? info.absoluteFilePath() : info.absolutePath());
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
