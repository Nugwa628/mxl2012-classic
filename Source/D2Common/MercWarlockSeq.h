// SPDX-License-Identifier: GPL-3.0-only
//
// Portions adapted from Iblis-Engine
//   https://github.com/CaptainLegbreak/Iblis-Engine
//   Commit: 515014b13e92bceeda884da80eb01051983c8fb1
//   Source: engine/patches/0045-cleave.patch
//   Licensed under the GNU General Public License, version 3 (LICENSE-GPL-3.0.txt).
//   See NOTICE for the D2MOO, Iblis-Codex, SDL and zlib notices.
//
// MODIFIED for mxl2012-classic on 2026-12-31:
//   Redivivus D2MonSeqTxt / D2MonSeqMonsterTbls structs, drawn frames capped at 15 (SC has 16 frames), matched to d2-server skill_warlock_weapon.rs.

#pragma once

#include "Source/D2Common/Merc.h"
#include "Source/D2Common/Skills/Skills.h"

namespace D2Common::Merc {

static D2MonSeqTxt gaPlayerSeqWarlock24_0[19] = {
    { 0, 10, 0, 0, 0 },  { 0, 10, 1, 0, 0 },  { 0, 10, 2, 0, 0 },  { 0, 10, 3, 0, 0 },
    { 0, 10, 4, 0, 0 },  { 0, 10, 5, 0, 0 },  { 0, 10, 6, 0, 0 },  { 0, 10, 7, 0, 0 },
    { 0, 10, 8, 0, 0 },  { 0, 10, 9, 0, 0 },  { 0, 10, 9, 0, 0 },  { 0, 10, 9, 0, 0 },
    { 0, 10, 10, 0, 1 }, { 0, 10, 11, 0, 0 }, { 0, 10, 12, 0, 0 }, { 0, 10, 13, 0, 0 },
    { 0, 10, 14, 0, 0 }, { 0, 10, 15, 0, 0 }, { 0, 10, 15, 0, 0 },
};

static D2MonSeqTxt gaPlayerSeqWarlock24_1[16] = {
    { 0, 10, 0, 0, 0 },  { 0, 10, 1, 0, 0 },  { 0, 10, 2, 0, 0 },  { 0, 10, 3, 0, 0 },
    { 0, 10, 4, 0, 0 },  { 0, 10, 5, 0, 0 },  { 0, 10, 6, 0, 0 },  { 0, 10, 7, 0, 0 },
    { 0, 10, 8, 0, 0 },  { 0, 10, 9, 0, 1 },  { 0, 10, 10, 0, 0 }, { 0, 10, 11, 0, 0 },
    { 0, 10, 12, 0, 0 }, { 0, 10, 13, 0, 0 }, { 0, 10, 14, 0, 0 }, { 0, 10, 15, 0, 0 },
};

static D2MonSeqTxt gaPlayerSeqWarlock24_2[20] = {
    { 0, 10, 0, 0, 0 },  { 0, 10, 1, 0, 0 },  { 0, 10, 2, 0, 0 },  { 0, 10, 3, 0, 0 },
    { 0, 10, 4, 0, 0 },  { 0, 10, 5, 0, 0 },  { 0, 10, 6, 0, 0 },  { 0, 10, 7, 0, 0 },
    { 0, 10, 8, 0, 0 },  { 0, 10, 9, 0, 0 },  { 0, 10, 10, 0, 1 }, { 0, 10, 11, 0, 0 },
    { 0, 10, 12, 0, 0 }, { 0, 10, 13, 0, 0 }, { 0, 10, 14, 0, 0 }, { 0, 10, 15, 0, 0 },
    { 0, 10, 15, 0, 0 }, { 0, 10, 15, 0, 0 }, { 0, 10, 15, 0, 0 }, { 0, 10, 15, 0, 0 },
};

static D2MonSeqTxt gaPlayerSeqWarlock24_4[18] = {
    { 0, 10, 0, 0, 0 },  { 0, 10, 1, 0, 0 },  { 0, 10, 2, 0, 0 },  { 0, 10, 3, 0, 0 },
    { 0, 10, 4, 0, 0 },  { 0, 10, 5, 0, 0 },  { 0, 10, 6, 0, 0 },  { 0, 10, 7, 0, 0 },
    { 0, 10, 8, 0, 0 },  { 0, 10, 9, 0, 0 },  { 0, 10, 10, 0, 1 }, { 0, 10, 11, 0, 0 },
    { 0, 10, 12, 0, 0 }, { 0, 10, 13, 0, 0 }, { 0, 10, 14, 0, 0 }, { 0, 10, 15, 0, 0 },
    { 0, 10, 15, 0, 0 }, { 0, 10, 15, 0, 0 },
};

static D2MonSeqTxt gaPlayerSeqWarlock24_5[22] = {
    { 0, 10, 0, 0, 0 },  { 0, 10, 1, 0, 0 },  { 0, 10, 2, 0, 0 },  { 0, 10, 3, 0, 0 },
    { 0, 10, 4, 0, 0 },  { 0, 10, 5, 0, 0 },  { 0, 10, 6, 0, 0 },  { 0, 10, 7, 0, 0 },
    { 0, 10, 8, 0, 0 },  { 0, 10, 9, 0, 0 },  { 0, 10, 10, 0, 1 }, { 0, 10, 11, 0, 0 },
    { 0, 10, 12, 0, 0 }, { 0, 10, 13, 0, 0 }, { 0, 10, 14, 0, 0 }, { 0, 10, 15, 0, 0 },
    { 0, 10, 15, 0, 0 }, { 0, 10, 15, 0, 0 }, { 0, 10, 15, 0, 0 }, { 0, 10, 15, 0, 0 },
    { 0, 10, 15, 0, 0 }, { 0, 10, 15, 0, 0 },
};

static D2MonSeqMonsterTbls gaPlayerSeqTblsWarlock24[14] = {
    { gaPlayerSeqWarlock24_0, 19, 19 },
    { gaPlayerSeqWarlock24_1, 16, 16 },
    { gaPlayerSeqWarlock24_2, 20, 20 },
    { gaPlayerSeqWarlock24_1, 16, 16 },
    { gaPlayerSeqWarlock24_4, 18, 18 },
    { gaPlayerSeqWarlock24_0, 19, 19 },
    { gaPlayerSeqWarlock24_0, 19, 19 },
    { gaPlayerSeqWarlock24_5, 22, 22 },
    { gaPlayerSeqWarlock24_0, 19, 19 },
    { gaPlayerSeqWarlock24_0, 19, 19 },
    { gaPlayerSeqWarlock24_0, 19, 19 },
    { gaPlayerSeqWarlock24_0, 19, 19 },
    { gaPlayerSeqWarlock24_0, 19, 19 },
    { gaPlayerSeqWarlock24_0, 19, 19 },
};

static D2MonSeqTxt gaPlayerSeqWarlock25_0[17] = {
    { 0, 10, 0, 0, 0 },  { 0, 10, 1, 0, 0 },  { 0, 10, 2, 0, 0 },  { 0, 10, 3, 0, 0 },
    { 0, 10, 4, 0, 0 },  { 0, 10, 5, 0, 0 },  { 0, 10, 6, 0, 0 },  { 0, 10, 7, 0, 0 },
    { 0, 10, 8, 0, 0 },  { 0, 10, 9, 0, 0 },  { 0, 10, 9, 0, 0 },  { 0, 10, 9, 0, 0 },
    { 0, 10, 10, 0, 1 }, { 0, 10, 11, 0, 0 }, { 0, 10, 12, 0, 0 }, { 0, 10, 13, 0, 0 },
    { 0, 10, 14, 0, 0 },
};

static D2MonSeqTxt gaPlayerSeqWarlock25_1[16] = {
    { 0, 10, 0, 0, 0 },  { 0, 10, 1, 0, 0 },  { 0, 10, 2, 0, 0 },  { 0, 10, 3, 0, 0 },
    { 0, 10, 4, 0, 0 },  { 0, 10, 5, 0, 0 },  { 0, 10, 6, 0, 0 },  { 0, 10, 7, 0, 0 },
    { 0, 10, 8, 0, 0 },  { 0, 10, 9, 0, 0 },  { 0, 10, 10, 0, 1 }, { 0, 10, 11, 0, 0 },
    { 0, 10, 12, 0, 0 }, { 0, 10, 13, 0, 0 }, { 0, 10, 14, 0, 0 }, { 0, 10, 15, 0, 0 },
};

static D2MonSeqTxt gaPlayerSeqWarlock25_2[21] = {
    { 0, 10, 0, 0, 0 },  { 0, 10, 1, 0, 0 },  { 0, 10, 2, 0, 0 },  { 0, 10, 3, 0, 0 },
    { 0, 10, 4, 0, 0 },  { 0, 10, 5, 0, 0 },  { 0, 10, 6, 0, 0 },  { 0, 10, 7, 0, 0 },
    { 0, 10, 8, 0, 0 },  { 0, 10, 9, 0, 0 },  { 0, 10, 10, 0, 0 }, { 0, 10, 11, 0, 1 },
    { 0, 10, 12, 0, 0 }, { 0, 10, 13, 0, 0 }, { 0, 10, 14, 0, 0 }, { 0, 10, 15, 0, 0 },
    { 0, 10, 15, 0, 0 }, { 0, 10, 15, 0, 0 }, { 0, 10, 15, 0, 0 }, { 0, 10, 15, 0, 0 },
    { 0, 10, 15, 0, 0 },
};

static D2MonSeqTxt gaPlayerSeqWarlock25_4[19] = {
    { 0, 10, 0, 0, 0 },  { 0, 10, 1, 0, 0 },  { 0, 10, 2, 0, 0 },  { 0, 10, 3, 0, 0 },
    { 0, 10, 4, 0, 0 },  { 0, 10, 5, 0, 0 },  { 0, 10, 6, 0, 0 },  { 0, 10, 7, 0, 0 },
    { 0, 10, 8, 0, 0 },  { 0, 10, 9, 0, 0 },  { 0, 10, 10, 0, 0 }, { 0, 10, 11, 0, 0 },
    { 0, 10, 12, 0, 1 }, { 0, 10, 13, 0, 0 }, { 0, 10, 14, 0, 0 }, { 0, 10, 15, 0, 0 },
    { 0, 10, 15, 0, 0 }, { 0, 10, 15, 0, 0 }, { 0, 10, 15, 0, 0 },
};

static D2MonSeqTxt gaPlayerSeqWarlock25_5[18] = {
    { 0, 10, 0, 0, 0 },  { 0, 10, 1, 0, 0 },  { 0, 10, 2, 0, 0 },  { 0, 10, 3, 0, 0 },
    { 0, 10, 4, 0, 0 },  { 0, 10, 5, 0, 0 },  { 0, 10, 6, 0, 0 },  { 0, 10, 7, 0, 0 },
    { 0, 10, 8, 0, 0 },  { 0, 10, 9, 0, 0 },  { 0, 10, 10, 0, 0 }, { 0, 10, 11, 0, 1 },
    { 0, 10, 12, 0, 0 }, { 0, 10, 13, 0, 0 }, { 0, 10, 14, 0, 0 }, { 0, 10, 15, 0, 0 },
    { 0, 10, 15, 0, 0 }, { 0, 10, 15, 0, 0 },
};

static D2MonSeqTxt gaPlayerSeqWarlock25_6[17] = {
    { 0, 10, 0, 0, 0 },  { 0, 10, 1, 0, 0 },  { 0, 10, 2, 0, 0 },  { 0, 10, 3, 0, 0 },
    { 0, 10, 4, 0, 0 },  { 0, 10, 5, 0, 0 },  { 0, 10, 6, 0, 0 },  { 0, 10, 7, 0, 0 },
    { 0, 10, 8, 0, 1 },  { 0, 10, 9, 0, 0 },  { 0, 10, 10, 0, 0 }, { 0, 10, 11, 0, 0 },
    { 0, 10, 12, 0, 0 }, { 0, 10, 13, 0, 0 }, { 0, 10, 14, 0, 0 }, { 0, 10, 15, 0, 0 },
    { 0, 10, 15, 0, 0 },
};

static D2MonSeqMonsterTbls gaPlayerSeqTblsWarlock25[14] = {
    { gaPlayerSeqWarlock25_0, 17, 17 },
    { gaPlayerSeqWarlock25_1, 16, 16 },
    { gaPlayerSeqWarlock25_2, 21, 21 },
    { gaPlayerSeqWarlock25_1, 16, 16 },
    { gaPlayerSeqWarlock25_4, 19, 19 },
    { gaPlayerSeqWarlock25_5, 18, 18 },
    { gaPlayerSeqWarlock25_5, 18, 18 },
    { gaPlayerSeqWarlock25_6, 17, 17 },
    { gaPlayerSeqWarlock25_1, 16, 16 },
    { gaPlayerSeqWarlock25_1, 16, 16 },
    { gaPlayerSeqWarlock25_1, 16, 16 },
    { gaPlayerSeqWarlock25_1, 16, 16 },
    { gaPlayerSeqWarlock25_0, 17, 17 },
    { gaPlayerSeqWarlock25_0, 17, 17 },
};

static D2MonSeqTxt gaPlayerSeqWarlock26_0[15] = {
    { 0, 10, 0, 0, 0 },  { 0, 10, 1, 0, 0 },  { 0, 10, 2, 0, 0 },  { 0, 10, 3, 0, 0 },
    { 0, 10, 4, 0, 0 },  { 0, 10, 5, 0, 0 },  { 0, 10, 6, 0, 0 },  { 0, 10, 7, 0, 0 },
    { 0, 10, 8, 0, 0 },  { 0, 10, 9, 0, 0 },  { 0, 10, 9, 0, 1 },  { 0, 10, 10, 0, 0 },
    { 0, 10, 11, 0, 0 }, { 0, 10, 12, 0, 0 }, { 0, 10, 13, 0, 0 },
};

static D2MonSeqMonsterTbls gaPlayerSeqTblsWarlock26[14] = {
    { gaPlayerSeqWarlock26_0, 15, 15 },
    { gaPlayerSeqWarlock26_0, 15, 15 },
    { gaPlayerSeqWarlock26_0, 15, 15 },
    { gaPlayerSeqWarlock26_0, 15, 15 },
    { gaPlayerSeqWarlock26_0, 15, 15 },
    { gaPlayerSeqWarlock26_0, 15, 15 },
    { gaPlayerSeqWarlock26_0, 15, 15 },
    { gaPlayerSeqWarlock26_0, 15, 15 },
    { gaPlayerSeqWarlock26_0, 15, 15 },
    { gaPlayerSeqWarlock26_0, 15, 15 },
    { gaPlayerSeqWarlock26_0, 15, 15 },
    { gaPlayerSeqWarlock26_0, 15, 15 },
    { gaPlayerSeqWarlock26_0, 15, 15 },
    { gaPlayerSeqWarlock26_0, 15, 15 },
};

} // namespace D2Common::Merc
