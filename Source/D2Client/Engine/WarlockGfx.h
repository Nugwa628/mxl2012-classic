// SPDX-License-Identifier: GPL-3.0-only
//
// Portions adapted from Iblis-Engine
//   https://github.com/CaptainLegbreak/Iblis-Engine
//   Commit: 515014b13e92bceeda884da80eb01051983c8fb1
//   Sources:
//     engine/patches/0254-missile-overlay-sounds.patch
//     engine/patches/0271-overlay-pair.patch
//     engine/patches/0272-overlay-variants.patch
//     engine/patches/0273-missile-layers.patch
//     engine/patches/0274-floor-missiles.patch
//     engine/patches/0275-missile-variants.patch
//     engine/patches/0276-missile-size-variants.patch
//     engine/patches/0277-missile-weapon-types.patch
//     engine/patches/0278-mirrored-blades.patch
//     engine/patches/0279-mirror-layers.patch
//     engine/patches/0280-hex-outline.patch
//   Licensed under the GNU General Public License, version 3 (LICENSE-GPL-3.0.txt).
//   See NOTICE for the D2MOO, Iblis-Codex, SDL and zlib notices.
//
// MODIFIED for classic on 2026-12-31:
//   Adapted to Redivivus C++17 types, u16 states resolved by name, WarlockTbls
//   sidecar row numbers, immutable fixed-address hex palette tables (Trap T9),
//   per-game mirror cast state, and COF frame clamping for both D2OpenGL and D2Uni.

#pragma once

#include <cstdint>
#include "Source/D2Headers/d2_platform.h"

struct D2UnitStrc;

namespace D2Client::ENGINE::WarlockGfx {

#if D2_HOST_CHECKS

void ResetGame();
void OnTablesFreed();

void RecordMirrorCast(uint32_t nUnitId, int32_t nCopies, int32_t nDurationFrames);
int32_t ResolveMirrorMode(D2UnitStrc* pUnit, int32_t nClassId, int32_t nMode, int32_t* pnMirrors);
bool IsMirrorCastMode(D2UnitStrc* pUnit, int32_t nClassId, int32_t nMode, int32_t* pnMirrors);
D2UnitStrc* GetMirrorWeapon(D2UnitStrc* pUnit, int32_t nComponent);

uint8_t* ApplyHexWeaponOutline(D2UnitStrc* pUnit, int32_t nBodyLoc, uint8_t* pBase);

int32_t ResolveOverlayVariant(D2UnitStrc* pUnit, int32_t nOverlay);
void OnOverlayAdded(D2UnitStrc* pUnit, int32_t nOverlay, int32_t nOverlayType, int32_t nColorScale, uint32_t nValue0, int32_t nValue1, int32_t nValue2, int32_t nRandomMod);

int32_t SelectNearestRadiusVariant(int32_t nRequestedRadius, const int32_t* pAvailableRadii, const int32_t* pAvailableRows, int32_t nCount, int32_t nBaseRow);
const char* FormatCleaveOverlayStem(uint8_t nHexKind, uint32_t nWeaponClassCode, bool bBack, int32_t* pnSlot);
void TriggerCleaveOverlay(D2UnitStrc* pUnit);
void DrawCleaveOverlay(D2UnitStrc* pUnit, uint32_t nLightColor, bool bBackPass, int32_t nDrawX, int32_t nDrawY);

int32_t ResolveMissileVariant(D2UnitStrc* pMissile, int32_t nClassId);
const char* ResolveMissileCelFile(D2UnitStrc* pMissile, int32_t nClassId, int32_t* pnResolvedClassId);
void InitMissileRadius(D2UnitStrc* pMissile);
void OnMissileExpired(D2UnitStrc* pMissile);
void DrawMissileLayers(D2UnitStrc* pMissile, uint32_t nDirection, int32_t nFrame, int32_t nDrawX, int32_t nDrawY, uint32_t dwColor, uint32_t bPerspective, uint32_t eDrawMode, void* pPalette);
bool IsFloorMissile(D2UnitStrc* pUnit);
void PlayMissileDiedSound(D2UnitStrc* pMissile);

#else

inline void ResetGame() {}
inline void OnTablesFreed() {}
inline void RecordMirrorCast(uint32_t, int32_t, int32_t) {}
inline int32_t ResolveMirrorMode(D2UnitStrc*, int32_t, int32_t nMode, int32_t*) { return nMode; }
inline bool IsMirrorCastMode(D2UnitStrc*, int32_t, int32_t, int32_t*) { return false; }
inline D2UnitStrc* GetMirrorWeapon(D2UnitStrc*, int32_t) { return nullptr; }
inline uint8_t* ApplyHexWeaponOutline(D2UnitStrc*, int32_t, uint8_t* pBase) { return pBase; }
inline int32_t ResolveOverlayVariant(D2UnitStrc*, int32_t nOverlay) { return nOverlay; }
inline void OnOverlayAdded(D2UnitStrc*, int32_t, int32_t, int32_t, uint32_t, int32_t, int32_t, int32_t) {}
inline int32_t SelectNearestRadiusVariant(int32_t, const int32_t*, const int32_t*, int32_t, int32_t nBaseRow) { return nBaseRow; }
inline const char* FormatCleaveOverlayStem(uint8_t, uint32_t, bool bBack, int32_t* pnSlot) { if (pnSlot) *pnSlot = bBack ? 1 : 0; return bBack ? "cleave_back" : "cleave"; }
inline void TriggerCleaveOverlay(D2UnitStrc*) {}
inline void DrawCleaveOverlay(D2UnitStrc*, uint32_t, bool, int32_t, int32_t) {}
inline int32_t ResolveMissileVariant(D2UnitStrc*, int32_t nClassId) { return nClassId; }
inline const char* ResolveMissileCelFile(D2UnitStrc*, int32_t, int32_t*) { return nullptr; }
inline void InitMissileRadius(D2UnitStrc*) {}
inline void OnMissileExpired(D2UnitStrc*) {}
inline void DrawMissileLayers(D2UnitStrc*, uint32_t, int32_t, int32_t, int32_t, uint32_t, uint32_t, uint32_t, void*) {}
inline bool IsFloorMissile(D2UnitStrc*) { return false; }
inline void PlayMissileDiedSound(D2UnitStrc*) {}

#endif  // D2_HOST_CHECKS

}  // namespace D2Client::ENGINE::WarlockGfx
