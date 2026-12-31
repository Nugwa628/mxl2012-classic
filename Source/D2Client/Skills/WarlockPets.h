// SPDX-License-Identifier: GPL-3.0-only
//
// Portions adapted from Iblis-Engine
//   https://github.com/CaptainLegbreak/Iblis-Engine
//   Commit: 515014b13e92bceeda884da80eb01051983c8fb1
//   Source: engine/patches/0031-blood-boil.patch, 0032-engorge.patch, 0153-skill-requirements.patch, 0167-consume-client-start.patch
//   Licensed under the GNU General Public License, version 3 (LICENSE-GPL-3.0.txt).
//   See NOTICE for the D2MOO, Iblis-Codex, SDL and zlib notices.
//
// MODIFIED for mxl2012-classic on 2026-12-31:
//   Redivivus C++17 types, u16 state lookup by name, WarlockTbls sidecar lookups, native CltSt61/CltDo106 Bind Demon with SetHomeType.

#pragma once

#include <cstdint>
#include "Source/D2Headers/d2_platform.h"

struct D2UnitStrc;
typedef uint32_t eD2Skills;

namespace D2Client::SKILLS::WarlockPets {

#if D2_HOST_CHECKS
void ResetGame();

BOOL __fastcall CheckRequiresPetType(D2UnitStrc* pUnit, eD2Skills eSkill);

BOOL __fastcall CltSt56Consume(D2UnitStrc* pUnit, eD2Skills eSkill, int32_t nSkillLvl);
BOOL __fastcall CltSt61BindDemon(D2UnitStrc* pUnit, eD2Skills eSkill, int32_t nSkillLvl);

BOOL __fastcall CltDo102Engorge(D2UnitStrc* pUnit, eD2Skills eSkill, int32_t nSkillLvl);
BOOL __fastcall CltDo105BloodBoil(D2UnitStrc* pUnit, eD2Skills eSkill, int32_t nSkillLvl);
BOOL __fastcall CltDo106BindDemon(D2UnitStrc* pUnit, eD2Skills eSkill, int32_t nSkillLvl);
#else
inline void ResetGame() {}
inline BOOL __fastcall CheckRequiresPetType(D2UnitStrc*, eD2Skills) { return 1; }
inline BOOL __fastcall CltSt56Consume(D2UnitStrc*, eD2Skills, int32_t) { return 0; }
inline BOOL __fastcall CltSt61BindDemon(D2UnitStrc*, eD2Skills, int32_t) { return 0; }
inline BOOL __fastcall CltDo102Engorge(D2UnitStrc*, eD2Skills, int32_t) { return 0; }
inline BOOL __fastcall CltDo105BloodBoil(D2UnitStrc*, eD2Skills, int32_t) { return 0; }
inline BOOL __fastcall CltDo106BindDemon(D2UnitStrc*, eD2Skills, int32_t) { return 0; }
#endif

} // namespace D2Client::SKILLS::WarlockPets
