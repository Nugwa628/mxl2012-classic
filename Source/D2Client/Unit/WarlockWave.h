// SPDX-License-Identifier: GPL-3.0-only
//
// Portions adapted from Iblis-Engine
//   https://github.com/CaptainLegbreak/Iblis-Engine
//   Commit: 515014b13e92bceeda884da80eb01051983c8fb1
//   Source: engine/patches/0040-flame-wave.patch (Source/Include/IblisFlameWave.h, Source/D2Client/UNIT/Missile.cpp)
//   Licensed under the GNU General Public License, version 3 (LICENSE-GPL-3.0.txt).
//   See NOTICE for the D2MOO, Iblis-Codex, SDL and zlib notices.
//
// MODIFIED for mxl2012-classic on 2026-12-31:
//   Adapted to Redivivus structs and APIs, per-game side-map for packed wave state
//   (no D2MissileDataStrc layout change), and sidecar MissileX.RangeCalc support.

#pragma once

#include <cstdint>
#include "Source/D2Headers/d2_platform.h"

struct D2UnitStrc;

namespace D2Client::UNIT::WarlockWave {

#if D2_HOST_CHECKS
void ResetGame();
void OnMissileFree(D2UnitStrc* pUnit);
void SetWave(D2UnitStrc* pMissile, uint32_t nWave);

void __fastcall CltDo71_FlameWave(D2UnitStrc* pMissile);
void __fastcall CltDo73_FlameWaveUnveiling(D2UnitStrc* pMissile);
#else
inline void ResetGame() {}
inline void OnMissileFree(D2UnitStrc*) {}
inline void SetWave(D2UnitStrc*, uint32_t) {}
#endif

}  // namespace D2Client::UNIT::WarlockWave
