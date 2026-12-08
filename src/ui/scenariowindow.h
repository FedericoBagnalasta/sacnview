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

// Scenario window (roadmap R2.4, docs/scenari.md): loads a scenario, runs it and shows the result
// of every step.

#include "scenario/scenario.h"
#include "scenario/scenariorunner.h"

#include <QPointer>
#include <QThread>
#include <QWidget>

namespace Ui
{
    class ScenarioWindow;
}

class ScenarioWindow : public QWidget
{
    Q_OBJECT

public:

    explicit ScenarioWindow(QWidget * parent = nullptr);
    ~ScenarioWindow() override;

private slots:
    void on_btnLoad_clicked();
    void on_btnFromTransmit_clicked();
    void on_btnReload_clicked();
    void on_btnStart_clicked();
    void on_btnStop_clicked();
    void on_btnSaveReport_clicked();

    void onRunStarted(int run);
    void onStepExecuted(const ScenarioStepResult & result);
    void onRunFinished(int run, bool passed);
    void onFinished(bool allPassed, bool aborted);
    void onMessage(const QString & text);
    void onCheckRequested(int run, int index, const QString & question);

private:

    bool loadFile(const QString & fileName);
    void fillSteps();
    void updateControls();
    void log(const QString & text);
    void releaseRunner();

    Ui::ScenarioWindow * ui;
    QString m_fileName;
    Scenario m_scenario;
    bool m_loaded = false;
    QThread m_thread;
    QPointer<ScenarioRunner> m_runner;
    QString m_lastReport; // CSV of the last execution
    int m_failedExpects = 0;
};
