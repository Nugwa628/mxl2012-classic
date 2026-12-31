// SPDX-License-Identifier: GPL-3.0-only
//
// Portions adapted from Iblis-Engine
//   https://github.com/CaptainLegbreak/Iblis-Engine
//   Commit: 515014b13e92bceeda884da80eb01051983c8fb1
//   Source: engine/patches/0006-skill-ring-of-fire.patch, 0023-client-periodic-skills.patch, 0033-sigils.patch, 0040-flame-wave.patch, 0261-cleave-client-rate.patch, 0278-mirrored-blades.patch, 0281-sigil-explosion-client.patch, 0284-eldritch-blast-flag.patch
//   Licensed under the GNU General Public License, version 3 (LICENSE-GPL-3.0.txt).
//   See NOTICE for the D2MOO, Iblis-Codex, SDL and zlib notices.
//
// MODIFIED for mxl2012-classic on 2026-12-31:
//   Redivivus C++17 types, per-game state struct, direct table slot wiring, WarlockTbls sidecar lookups.

#pragma once

#include <cstdint>
#include "Source/D2Headers/d2_platform.h"

struct D2UnitStrc;
typedef uint32_t eD2Skills;

namespace D2Client::SKILLS::WarlockCasts {

#if D2_HOST_CHECKS
void ResetGame();
void TickPeriodic();

BOOL __fastcall CltSt57MirroredBlades(D2UnitStrc* pUnit, eD2Skills eSkill, int32_t nSkillLvl);
BOOL __fastcall CltSt59Cleave(D2UnitStrc* pUnit, eD2Skills eSkill, int32_t nSkillLvl);
BOOL __fastcall CltSt60EldritchBlast(D2UnitStrc* pUnit, eD2Skills eSkill, int32_t nSkillLvl);

BOOL __fastcall CltDo98SigilDeathExplosion(D2UnitStrc* pUnit, eD2Skills eSkill, int32_t nSkillLvl);
BOOL __fastcall CltDo99RingOfFire(D2UnitStrc* pUnit, eD2Skills eSkill, int32_t nSkillLvl);
BOOL __fastcall CltDo100FlameWave(D2UnitStrc* pUnit, eD2Skills eSkill, int32_t nSkillLvl);
BOOL __fastcall CltDo101Sigil(D2UnitStrc* pUnit, eD2Skills eSkill, int32_t nSkillLvl);
BOOL __fastcall CltDo103Cleave(D2UnitStrc* pUnit, eD2Skills eSkill, int32_t nSkillLvl);
BOOL __fastcall CltDo109EldritchBlast(D2UnitStrc* pUnit, eD2Skills eSkill, int32_t nSkillLvl);
#else
inline void ResetGame() {}
inline void TickPeriodic() {}
inline BOOL __fastcall CltSt57MirroredBlades(D2UnitStrc*, eD2Skills, int32_t) { return 0; }
inline BOOL __fastcall CltSt59Cleave(D2UnitStrc*, eD2Skills, int32_t) { return 0; }
inline BOOL __fastcall CltSt60EldritchBlast(D2UnitStrc*, eD2Skills, int32_t) { return 0; }
inline BOOL __fastcall CltDo98SigilDeathExplosion(D2UnitStrc*, eD2Skills, int32_t) { return 0; }
inline BOOL __fastcall CltDo99RingOfFire(D2UnitStrc*, eD2Skills, int32_t) { return 0; }
inline BOOL __fastcall CltDo100FlameWave(D2UnitStrc*, eD2Skills, int32_t) { return 0; }
inline BOOL __fastcall CltDo101Sigil(D2UnitStrc*, eD2Skills, int32_t) { return 0; }
inline BOOL __fastcall CltDo103Cleave(D2UnitStrc*, eD2Skills, int32_t) { return 0; }
inline BOOL __fastcall CltDo109EldritchBlast(D2UnitStrc*, eD2Skills, int32_t) { return 0; }
#endif

} // namespace D2Client::SKILLS::WarlockCasts
