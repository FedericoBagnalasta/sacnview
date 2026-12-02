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

#include "sacn/sacnlistener.h"

#include <QString>

/**
 * @brief MergeResultToCsv - the merge result of a listener as CSV, one row per address
 * (1-512): level (empty if no source), winning priority, winning source and CID, the other
 * sources sending the address, the merge mode and whether synchronization is applied.
 * Used to compare the expected result with the output of a receiver under test.
 */
QString MergeResultToCsv(const sACNMergedSourceList & merged, const QString & mergeMode, bool syncApplied);

bool SaveMergeResultCsv(
    const QString & filename,
    const sACNMergedSourceList & merged,
    const QString & mergeMode,
    bool syncApplied);
