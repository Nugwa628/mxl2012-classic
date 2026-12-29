/* The scripted library's own controls. Only a build with D2_XPLAY=stub has them.
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The scripted library behaves as d2_xplay_client.h and contracts/ABI.md say, without a network: a sign-in, heroes, games
 * and a world of 60 seconds. A script makes it fail in every way the real one can. It comes from xp_stub_script or, without
 * that, from the environment variable D2_XPLAY_STUB when xp_open is called. Words with spaces between them:
 *
 *   sign_in=REASON[:DETAIL]    the next openings of BNET end so; NONE: they work (also realm=, game=)
 *   drop_bnet=MS:REASON        BNET ends so MS milliseconds after it opened (also drop_realm=, drop_game=)
 *   hang=bnet|realm|game       that channel never answers: NO_ANSWER after its limit
 *   delay=MS                   how long each opening takes, 50
 *   limit=MS                   instead of the 30, 15 and 30 seconds of patience
 *   mcpHH=NUMBER               the result in the answer to realm message HH, hexadecimal; mcp04=0x2b: the game is full
 *   pages=0|1|refused          no charm page, a charm page (1), or a Welcome that refuses it
 *   seconds=N                  the world's length, 60; then GAME ends with GAME_OVER
 *   saved=none|owner|invited   the login that is saved on this device; without it the one that really is
 *   storage=0                  the login can't be saved: STORAGE
 *   owner_file=0               a build that can't use an owner's file; xp_sign_in_methods says so once xp_open has the script
 *   stall=1                    nothing that is sent gets taken: XP_E_FULL after 256 KiB
 *   fault=1                    the next call fails inside: XP_E_INTERNAL
 *   strict=1                   as the real library: GAME ends with INTERNAL unless xp_set_tables brought every kind, and
 *                              xp_open refuses a fingerprint of zeros with NO_REALM; else each is only a line in the log
 *
 * REASON is a name from the header without XP_REASON_, or its number. For trying the menus by hand: a code or an account name
 * that is such a name without underscores (BADCODE, RATELIMITED) ends the sign-in with it. Any other one is good. */
#ifndef D2_XPLAY_STUB_H
#define D2_XPLAY_STUB_H

#include "xplay/include/d2_xplay_client.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Replaces the script; null: back to the environment's at the next xp_open. XP_E_ARGUMENT changes nothing. */
int32_t XP_CALL xp_stub_script(const char* words) XP_NOEXCEPT;
/* Puts one whole frame behind those that wait on an OPEN channel, as if the server had sent it. */
int32_t XP_CALL xp_stub_receive(int32_t channel, const uint8_t* frame, uint32_t size) XP_NOEXCEPT;

#ifdef __cplusplus
}
#endif

#endif /* D2_XPLAY_STUB_H */
