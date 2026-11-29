// EdaReadersPldRfVlsi.cpp — Modular PLD HDL, RF Network/MDIF, CNC Drill, VLSI Symbolic/IRSIM & Power Intent Readers
#include "EdaReaders.h"
#include "FormatSupport.h"
#include "PathUtils.h"
#include "ZipDeflate.h"
#include "ByteIO.h"

#ifndef _WIN32
#include <dirent.h>
#endif

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace Explorer2 {

#include "formats/common/FormatPrologueCommon.h"
#include "formats/common/FormatLoaderDispatch.h"
#include "formats/common/EdaFormatCommon.h"
#include "formats/common/WaveformPlotCommon.h"
#include "formats/common/PldBoolExprCommon.h"

#include "formats/waveforms/AlteraVectorWaveformVwf.h"
#include "formats/eda/KeysightAdsMdifRf.h"
#include "formats/eda/Touchstone2NetworkTs2.h"
#include "formats/eda/SiebMeyerDrillSie.h"
#include "formats/eda/AllianceVlsiLayoutAp.h"
#include "formats/eda/IrsimSwitchNetlistSim.h"
#include "formats/eda/DataIoAbelPldAbl.h"
#include "formats/eda/WinCuplPldDesign.h"
#include "formats/eda/Btor2WordLevelModel.h"
#include "formats/eda/CadenceCommonPowerCpf.h"

namespace EdaReaders {

namespace {
constexpr LoaderDispatch::EdaEntry kPldRfVlsiEdaTable[] = {
    { L".vwf",   Formats::ParseAlteraVectorWaveformVwf },
    { L".mdif",  Formats::ParseKeysightAdsMdifRf       },
    { L".ts2",   Formats::ParseTouchstone2NetworkTs2   },
    { L".sie",   Formats::ParseSiebMeyerDrillSie       },
    { L".ap",    Formats::ParseAllianceVlsiLayoutAp    },
    { L".sim",   Formats::ParseIrsimSwitchNetlistSim   },
    { L".abl",   Formats::ParseDataIoAbelPldAbl        },
    { L".pld",   Formats::ParseWinCuplPldDesign        },
    { L".btor2", Formats::ParseBtor2WordLevelModel     },
    { L".cpf",   Formats::ParseCadenceCommonPowerCpf   },
};
} // namespace

bool IsPldRfVlsiEdaExtension(const std::wstring& extLower) {
    return LoaderDispatch::HasEdaExt(kPldRfVlsiEdaTable, extLower);
}

bool TryParsePldRfVlsiEda(
    const std::wstring& extLower,
    const uint8_t* data,
    size_t size,
    const std::wstring& fullPath,
    ParsedEdaBoard& outBoard)
{
    bool matched = false;
    return LoaderDispatch::DispatchEda(kPldRfVlsiEdaTable, extLower, data, size, fullPath, outBoard, matched);
}

} // namespace EdaReaders

} // namespace Explorer2
