// SPDX-License-Identifier: MIT
//
// Copyright (c) 2026 CaptainLegbreak
// Portions adapted from Iblis-2R-Debug
//   https://github.com/CaptainLegbreak/Iblis-2R-Debug
//   Commit: 7b4dc083eff8a1782cb1411d35b40dcb6b419faf
//   Source: Source/D2Client/Skills/SkillsWar.cpp:478-502,732-771
//   Licensed under the MIT License (3rdparty/iblis-2r-debug/LICENSE).
//   See NOTICE for the D2MOO notice.
//
// MODIFIED for mxl2012-classic on 2026-12-31:
//   Redivivus C++17 types, WarlockTbls calc5 lookup, classic missile spawn APIs.

#pragma once

#include <cstdint>
#include "Source/D2Headers/d2_platform.h"

struct D2UnitStrc;
typedef uint32_t eD2Skills;

namespace D2Client::SKILLS::WarlockBlades {

#if D2_HOST_CHECKS
BOOL __fastcall CltDo104WeaponFan(D2UnitStrc* pUnit, eD2Skills eSkill, int32_t nSkillLvl);
#else
inline BOOL __fastcall CltDo104WeaponFan(D2UnitStrc*, eD2Skills, int32_t) { return 0; }
#endif

} // namespace D2Client::SKILLS::WarlockBlades
