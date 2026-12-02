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

#include "mergeresultexport.h"

#include <QFile>
#include <QStringList>
#include <QTextStream>

#include <algorithm>

namespace
{
    QString quoted(QString field)
    {
        field.replace(QLatin1Char('"'), QLatin1String("\"\""));
        return QLatin1Char('"') + field + QLatin1Char('"');
    }
}

QString MergeResultToCsv(const sACNMergedSourceList & merged, const QString & mergeMode, bool syncApplied)
{
    QString csv;
    QTextStream out(&csv);
    const QLatin1String eol("\r\n");

    out << "Address,Level,Priority,Winning source,Winning CID,Other sources,Merge mode,Sync in reception" << eol;

    const int addresses = std::min<int>(static_cast<int>(merged.size()), MAX_DMX_ADDRESS);
    for (int i = 0; i < addresses; ++i)
    {
        const sACNMergedAddress & address = merged[i];
        out << (i + 1) << ',';

        if (address.winningSource && address.level >= 0)
        {
            out << address.level << ',' << address.winningPriority << ',';
            out << quoted(address.winningSource->name) << ',';
            out << CID::CIDIntoQString(address.winningSource->src_cid) << ',';
        }
        else
        {
            out << ",,,,";
        }

        QStringList others;
        for (const sACNSource * source : address.otherSources)
        {
            if (source && source != address.winningSource) others << source->name;
        }
        others.sort();
        out << quoted(others.join(QLatin1String("; "))) << ',';

        out << quoted(mergeMode) << ',' << (syncApplied ? "On" : "Off") << eol;
    }

    out.flush();
    return csv;
}

bool SaveMergeResultCsv(
    const QString & filename,
    const sACNMergedSourceList & merged,
    const QString & mergeMode,
    bool syncApplied)
{
    QFile file(filename);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    const QByteArray data = MergeResultToCsv(merged, mergeMode, syncApplied).toUtf8();
    return file.write(data) == data.size();
}
