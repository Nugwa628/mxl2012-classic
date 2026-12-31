// SPDX-License-Identifier: GPL-3.0-only
//
// Portions adapted from Iblis-Engine
//   https://github.com/CaptainLegbreak/Iblis-Engine
//   Commit: 515014b13e92bceeda884da80eb01051983c8fb1
//   Source: engine/patches/0255-warlock-client-missiles.patch, engine/patches/0268-echo-client-hit.patch
//   Licensed under the GNU General Public License, version 3 (LICENSE-GPL-3.0.txt).
//   See NOTICE for the D2MOO, Iblis-Codex, SDL and zlib notices.
//
// MODIFIED for mxl2012-classic on 2026-12-31:
//   Adapted to Redivivus structs and APIs, per-game side-map state (no D2MissileDataStrc change),
//   no 0x73 wire change (C4), u16 state lookup by name, Median table lookups, and client-side Miasma Chains (do 120).

#pragma once

#include <cstdint>
#include "Source/D2Headers/d2_platform.h"

struct D2UnitStrc;
typedef uint32_t eD2Skills;

namespace D2Client::UNIT::WarlockChains {

#if D2_HOST_CHECKS
void ResetGame();
void OnMissileFree(D2UnitStrc* pUnit);

void __fastcall CltDo74_FollowHome(D2UnitStrc* pMissile);
void __fastcall CltDo75_EchoingStrike(D2UnitStrc* pMissile);
void __fastcall CltDo76_MiasmaChains(D2UnitStrc* pMissile);
int32_t __fastcall CltHit05_EchoingStrike(D2UnitStrc* pMissile, D2UnitStrc* pTarget);
int32_t __fastcall CltHit65_MiasmaChains(D2UnitStrc* pMissile, D2UnitStrc* pTarget);

BOOL __fastcall CltDoFuncMiasmaChains(D2UnitStrc* pUnit, eD2Skills eSkill, int nSkillLvl);
#else
inline void ResetGame() {}
inline void OnMissileFree(D2UnitStrc*) {}
#endif

}  // namespace D2Client::UNIT::WarlockChains
