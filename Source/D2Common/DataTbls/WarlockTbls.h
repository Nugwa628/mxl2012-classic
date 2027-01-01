// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <cstdint>
#include "Source/D2Headers/d2_platform.h"

struct D2PoolManagerStrc;

// The Warlock sidecar tables skillsx, missilesx and overlayx, one row per base row.
namespace D2Common::DATATBLS::WarlockTbls {

// Base row counts that name an edition. Missiles and overlay do not decide it.
inline constexpr int32_t WARLOCK_STATES = 314;
inline constexpr int32_t WARLOCK_STATS = 511;
inline constexpr int32_t WARLOCK_SKILLS = 1078;
inline constexpr int32_t WARLOCK_MONSTATS = 1825;
inline constexpr int32_t WARLOCK_PETTYPES = 68;
inline constexpr int32_t V005_STATES = 255;
inline constexpr int32_t V005_STATS = 508;
inline constexpr int32_t V005_SKILLS = 1038;
inline constexpr int32_t V005_MONSTATS = 1822;
inline constexpr int32_t V005_PETTYPES = 66;

inline constexpr uint32_t FILE_MAGIC = 0x58544b57;  // the bytes "WKTX"
inline constexpr uint32_t FILE_VERSION = 1;

// A .bin file is this header and then nRowCount rows of nRowSize bytes, little endian.
struct FileHeader {
    uint32_t nMagic;
    uint32_t nVersion;
    uint32_t nRowSize;
    uint32_t nRowCount;
};

inline constexpr uint8_t SKILLX_REQUIRES_WEAPON = 0x1;
inline constexpr uint8_t SKILLX_REQUIRES_PETTYPE = 0x2;

// Calc, PassiveCalc and LocalDelay are offsets into skillscode, -1 for no formula.
struct SkillX {
    int32_t Param[12];       // Param9..Param20
    int32_t Calc[6];         // calc5..calc10
    int16_t PassiveStat[9];  // passivestat6..passivestat14, -1 for none
    int16_t _pad;
    int32_t PassiveCalc[9];  // passivecalc6..passivecalc14
    uint8_t Flags;           // SKILLX_*
    uint8_t WeaponCount;     // passivereqweaponcount
    uint8_t VfxWeaponState;  // vfxweaponstate
    uint8_t _pad2;
    int32_t LocalDelay;      // localdelay
};

// RangeCalc and RadiusCalc are offsets into misscode, -1 for no formula. Row numbers are -1 for none.
struct MissileX {
    int32_t RangeCalc;   // Range
    int32_t RadiusCalc;  // Radius
    int16_t Under;       // under: missiles row
    int16_t Beam;        // beam: missiles row
    int16_t BeamStep;    // beamstep
    int16_t DiedSound;   // diedsound: sounds row
    int16_t Burn;        // burn: client-only post-expiry missile row, -1 for none
    uint8_t Floor;       // floor
    uint8_t Variants;    // variants
    uint8_t Tiles;       // tiles: count of tiled cels (0/1 = untiled, 2..16 = _t0.._t{N-1})
    uint8_t _pad[3];
};

struct OverlayX {
    int16_t Pair;      // pair: overlay row, -1 for none
    uint8_t Variants;  // variants
    uint8_t _pad;
};

static_assert(sizeof(FileHeader) == 16);
static_assert(sizeof(SkillX) == 136);
static_assert(sizeof(MissileX) == 24);
static_assert(sizeof(OverlayX) == 4);

#if D2_HOST_CHECKS
void LoadSkills(D2PoolManagerStrc* pMemory);    // after skills, before skillscode is saved
void LoadMissiles(D2PoolManagerStrc* pMemory);  // after missiles, before misscode is saved
void LoadOverlays(D2PoolManagerStrc* pMemory);  // after overlay
void Validate();                                // after all base tables; halts on bad or mixed data
void Free();
bool Present();                                 // Warlock edition, valid after Validate()
const SkillX* Skill(int nSkill);                // nullptr: not Present() or no such row
const MissileX* Missile(int nMissile);
const OverlayX* Overlay(int nOverlay);
int32_t HexAuraState(int nHexIndex);            // 0=bane, 1=siphon, 2=purge; -1 if unavailable
int32_t HexTargetState(int nHexIndex);          // 0=bane, 1=siphon, 2=purge; -1 if unavailable
int32_t SkillChannelingState();                 // classic skill_channeling state ID; -1 if unavailable
#else
inline void LoadSkills(D2PoolManagerStrc*) {}
inline void LoadMissiles(D2PoolManagerStrc*) {}
inline void LoadOverlays(D2PoolManagerStrc*) {}
inline void Validate() {}
inline void Free() {}
inline bool Present() { return false; }
inline const SkillX* Skill(int) { return nullptr; }
inline const MissileX* Missile(int) { return nullptr; }
inline const OverlayX* Overlay(int) { return nullptr; }
inline int32_t HexAuraState(int) { return -1; }
inline int32_t HexTargetState(int) { return -1; }
inline int32_t SkillChannelingState() { return -1; }
#endif

}  // namespace D2Common::DATATBLS::WarlockTbls
