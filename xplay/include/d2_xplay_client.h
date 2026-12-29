/* The realm library's C interface: sign-in, realm and game over QUIC for the 1.14d engine.
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Two libraries have it: the real one (Rust, xplay/ffi) and a scripted one for tests (xplay/stub).
 * The rules are in contracts/ABI.md. In short:
 *
 *   - One client per process, no handle. A call at a wrong moment returns an error, it never crashes.
 *   - Every function may be called from any thread. Nothing calls back into the game.
 *   - Only xp_recv with a timeout, xp_close and xp_sign_out wait. All other calls return at once.
 *   - No exception and no panic crosses this border. A fault inside ends all channels with XP_REASON_INTERNAL.
 *   - The library copies everything it is given. The game owns every buffer.
 *   - Frames on the game channel are 1.14d messages of at most 512 bytes: Game.cpp reads into 512.
 */
#ifndef D2_XPLAY_CLIENT_H
#define D2_XPLAY_CLIENT_H

#include <stdint.h>

#if defined(_WIN32)
#  define XP_CALL __cdecl
#else
#  define XP_CALL
#endif
#if defined(_WIN32) && defined(XP_DLL)
#  define XP_API __declspec(dllimport)
#else
#  define XP_API
#endif
#if defined(__cplusplus) && (__cplusplus >= 201103L || (defined(_MSVC_LANG) && _MSVC_LANG >= 201103L))
#  define XP_NOEXCEPT noexcept
#else
#  define XP_NOEXCEPT
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Raised by any change that an older caller or library can't take. New reasons and log lines don't raise it. */
#define XP_ABI_VERSION 1u

/* ---- results: 0 or more is good, below 0 is one of these ---- */
#define XP_OK          0
#define XP_E_ARGUMENT  (-1)  /* null, wrong size, not UTF-8, too long, unknown value */
#define XP_E_STATE     (-2)  /* not now: not open, not signed in, already open */
#define XP_E_EMPTY     (-3)  /* nothing there within the timeout; ask again */
#define XP_E_ENDED     (-4)  /* the channel has ended and every frame before that was handed out; see xp_channel_info */
#define XP_E_SPACE     (-5)  /* the buffer is too small; *size is set as for XP_OK and nothing is lost */
#define XP_E_FULL      (-6)  /* the send queue is full; the frame was not taken */
#define XP_E_REFUSED   (-7)  /* this frame may never be sent here; the channel goes on */
#define XP_E_BUSY      (-8)  /* another thread is in xp_recv for this channel, or in xp_open, xp_close or xp_sign_out */
#define XP_E_INTERNAL  (-9)  /* a fault inside the library was caught */
#define XP_E_ABI       (-10) /* the header and the library don't fit together */
#define XP_E_NO_REALM  (-11) /* xp_open: this build names no realm (an empty host, or a fingerprint of zeros) */

/* ---- channels ---- */
#define XP_CHANNEL_BNET   0  /* chat server; open means signed in */
#define XP_CHANNEL_REALM  1  /* characters and games */
#define XP_CHANNEL_GAME   2
#define XP_CHANNEL_COUNT  3

#define XP_STATE_CLOSED   0  /* not used yet, or closed by xp_close_channel */
#define XP_STATE_OPENING  1
#define XP_STATE_OPEN     2
#define XP_STATE_ENDED    3  /* by the other side, the network or a fault; the reason says why */

/* Longest frame in either direction, header included. A longer one from the realm ends the channel. */
#define XP_MAX_BNET_FRAME   8192
#define XP_MAX_REALM_FRAME  1024
#define XP_MAX_GAME_FRAME   512

/* ---- why a channel ended. Values never change meaning. An unknown one is to be shown like XP_REASON_PROTOCOL. ---- */
#define XP_REASON_NONE               0
#define XP_REASON_INTERNAL           1
#define XP_REASON_PROTOCOL           2  /* the other side sent something broken */
#define XP_REASON_CLOSED             3  /* the server ended it without saying why */
#define XP_REASON_LOST               4  /* the connection was there and is gone */

#define XP_REASON_NO_NETWORK        10  /* this device is offline */
#define XP_REASON_NO_ADDRESS        11  /* the realm's name was not found */
#define XP_REASON_NO_ANSWER         12
#define XP_REASON_CERTIFICATE       13  /* the server is not the one it should be; never offer to go on */

#define XP_REASON_CLASSIC_OFF       20  /* reached, and it is the right realm, but it doesn't take 1.14d players (yet) */
#define XP_REASON_CLIENT_TOO_OLD    21
#define XP_REASON_UNAVAILABLE       22  /* full, or down for maintenance; try later */

#define XP_REASON_BAD_CODE          30  /* unknown, used or expired; the realm doesn't say which */
#define XP_REASON_BAD_PROOF         31
#define XP_REASON_UNKNOWN_DEVICE    32  /* this device's login was revoked or never known */
#define XP_REASON_NAME_TAKEN        33
#define XP_REASON_INVALID_NAME      34
#define XP_REASON_RATE_LIMITED      35  /* detail: seconds to wait, 0 if not told */
#define XP_REASON_BANNED            36
#define XP_REASON_OWNER_PROOF_STALE 37  /* the PC that linked this device has to sign in again */
#define XP_REASON_ACCOUNT_IN_USE    38
#define XP_REASON_NOT_ALLOWED       39
#define XP_REASON_TOO_MANY_DEVICES  40
#define XP_REASON_BAD_PASSWORD      41  /* or an unknown account name */
#define XP_REASON_OWNER_FILE_BROKEN 42  /* can't be read, or belongs to another PC */
#define XP_REASON_OWNER_REFUSED     43  /* the realm did not accept the proof of ownership */
#define XP_REASON_NO_SAVED_LOGIN    44
#define XP_REASON_STORAGE           45  /* the login could not be saved on this device */
#define XP_REASON_OWNER_FILE_OLD    46  /* start D2R once on that PC, then take the file again */
#define XP_REASON_OTHER_OWNER       47  /* this account belongs to another copy of D2R */
#define XP_REASON_LINKED            48  /* good news that ends a sign-in with a link code: this device is linked, its login is
                                         * saved and the code is used up, but the owner's PC is still signed in. Sign out
                                         * there, then XP_SIGN_IN_SAVED; never the code again */

#define XP_REASON_NO_ENDPOINT       60  /* the game channel was opened without a joined game */
#define XP_REASON_TICKET            61  /* expired or refused; join again */
#define XP_REASON_WARLOCK           62  /* this hero can only be played in D2R */
#define XP_REASON_AREA              63  /* this hero stands where 1.14d can't go */
#define XP_REASON_MODS              64  /* the realm's mod doesn't fit this version */
#define XP_REASON_SEAT_PROOF        65
#define XP_REASON_GAME_FULL         66
#define XP_REASON_GAME_OVER         67
#define XP_REASON_REVOKED           68  /* the seat was taken away: ban, revoked device or a login elsewhere */
#define XP_REASON_NEEDS_EXPANSION   69  /* the game needs an expansion that this account doesn't have */
#define XP_REASON_NOT_TRANSLATABLE  70  /* the server sent something 1.14d can't show and that can't be left out */
#define XP_REASON_TOO_SLOW          71  /* the game did not fetch its frames in time */
#define XP_REASON_PAGE              72  /* this hero has items on a page that 1.14d can't show */

/* ---- structures. The caller sets struct_size to sizeof of the structure, clears the rest and fills it. ---- */

#define XP_TRUST_FINGERPRINT 1u  /* trust: SHA-256 of the server's certificate, 32 bytes */
#define XP_TRUST_CA          2u  /* trust: the realm's CA certificate, DER */

typedef struct xp_config {
    uint32_t       struct_size;
    uint32_t       abi_version;     /* XP_ABI_VERSION */
    const char*    host;            /* name or address, with ":port" if it is not the usual one; IPv6 as [::1]:port */
    const char*    server_name;     /* in the certificate; null: the name in host */
    const uint8_t* trust;
    uint32_t       trust_size;
    uint32_t       trust_kind;
    const char*    data_dir;        /* a folder only this app can read, for this realm's login; it exists */
    const char*    client_version;  /* as shown to the player, for the realm's list of versions; 1..32 bytes */
} xp_config;

#define XP_SIGN_IN_SAVED       1u  /* with the login saved on this device */
#define XP_SIGN_IN_INVITE      2u  /* code and account; makes the account and saves the login */
#define XP_SIGN_IN_LINK_CODE   3u  /* code from the owner's PC; saves the login */
#define XP_SIGN_IN_OWNER_FILE  4u  /* account, password and the owner's D2R file; saves nothing */
/* There is no way in with an account and a password alone: the realm asks every such account for the owner's proof too.
 * XP_SIGN_IN_SAVED ignores account and password, so it is never a way out for them. */

typedef struct xp_sign_in_request {
    uint32_t       struct_size;
    uint32_t       method;
    const char*    code;            /* as typed: case, spaces and hyphens don't matter */
    const char*    account;
    const char*    password;
    const char*    device_label;    /* shown to the owner in the list of devices; 0..32 bytes; null: none */
    const uint8_t* owner_file;
    uint32_t       owner_file_size; /* at most 65536 */
    uint32_t       reserved;        /* 0 */
    const char*    owner_machine;   /* the machine id of the PC the file is from; null: this PC's */
    const char*    owner_volume;    /* that PC's volume serial number, hexadecimal; null: this PC's */
} xp_sign_in_request;

#define XP_PRINCIPAL_NONE     0u
#define XP_PRINCIPAL_OWNER    1u
#define XP_PRINCIPAL_INVITED  2u

typedef struct xp_login_info {
    uint32_t struct_size;
    uint32_t principal;
    uint32_t method;                /* of the login: XP_SIGN_IN_*; a saved one: how it was made */
    uint32_t reserved;
    char     account[32];           /* ends with a zero byte */
} xp_login_info;

typedef struct xp_channel_info {
    uint32_t struct_size;
    int32_t  state;                 /* XP_STATE_* */
    int32_t  reason;                /* XP_REASON_*; 0 unless the state is ENDED */
    uint32_t detail;                /* see the reason; else the server's own number, for the log only */
    uint32_t opened;                /* goes up by one with each opening of this channel, also a failed one */
    uint32_t waiting;               /* frames that xp_recv would hand out now */
} xp_channel_info;

/* ---- the engine's tables, for xp_set_tables: the kinds, and the bytes of a row of each. reports/world-tables.md has the
 *      layout of the rows and where the engine keeps them. ---- */
#define XP_TABLE_STATS     1u
#define XP_TABLE_SKILLS    2u
#define XP_TABLE_MONSTERS  3u
#define XP_TABLE_LOOKS     4u
#define XP_TABLE_OBJECTS   5u
#define XP_TABLE_STATES    6u
#define XP_TABLE_CLASSES   7u
#define XP_TABLE_ITEMS     8u
#define XP_TABLE_RUNES     9u
#define XP_TABLE_COUNTS    10u

#define XP_ROW_STATS     12u
#define XP_ROW_SKILLS    2u
#define XP_ROW_MONSTERS  2u
#define XP_ROW_LOOKS     16u
#define XP_ROW_OBJECTS   1u
#define XP_ROW_STATES    1u
#define XP_ROW_CLASSES   1u
#define XP_ROW_ITEMS     40u
#define XP_ROW_RUNES     48u
#define XP_ROW_COUNTS    36u

#define XP_MAX_TABLE_ROWS  65536u

/* ---- the library ---- */

XP_API uint32_t XP_CALL xp_abi_version(void) XP_NOEXCEPT;
/* A line for the log and the licence page; it stays valid. The scripted library's begins with "stub". */
XP_API const char* XP_CALL xp_build_info(void) XP_NOEXCEPT;

/* Makes the client. No traffic yet. XP_E_STATE if there is one. */
XP_API int32_t XP_CALL xp_open(const xp_config* config) XP_NOEXCEPT;
/* Ends everything, wakes every xp_recv and frees all threads and sockets; at most 3 seconds. Good at any time, also twice.
 * After it xp_open may be called again. */
XP_API int32_t XP_CALL xp_close(void) XP_NOEXCEPT;

/* ---- sign-in: opens XP_CHANNEL_BNET ---- */

/* The ways to sign in that this build has: bit n for method n, so 1u << XP_SIGN_IN_SAVED and so on. The same at every call,
 * good at any time. A menu offers no other. One that is missing ends the sign-in with XP_REASON_NOT_ALLOWED before anything
 * is sent. */
XP_API uint32_t XP_CALL xp_sign_in_methods(void) XP_NOEXCEPT;

/* Starts it; the state of XP_CHANNEL_BNET tells the rest. XP_E_STATE while that channel is OPENING or OPEN. */
XP_API int32_t XP_CALL xp_sign_in(const xp_sign_in_request* request) XP_NOEXCEPT;
/* The one signed in now. XP_E_STATE if nobody is. */
XP_API int32_t XP_CALL xp_signed_in(xp_login_info* out) XP_NOEXCEPT;
/* The login saved on this device for this realm. XP_E_EMPTY if there is none. */
XP_API int32_t XP_CALL xp_saved_login(xp_login_info* out) XP_NOEXCEPT;
/* Closes all channels and removes the saved login from this device, at most 3 seconds. The account stays. XP_OK also
 * without one; XP_E_STATE before xp_open. */
XP_API int32_t XP_CALL xp_sign_out(void) XP_NOEXCEPT;

/* ---- the engine's tables ---- */

/* Gives the library one of the tables that the engine has loaded; a game is translated with them. One call for each kind,
 * in any order. rows: row_size * row_count bytes, packed and little-endian, no alignment needed; copied before the call
 * returns. A second call for a kind replaces the first. They stay until xp_close.
 * After xp_open and before XP_CHANNEL_GAME is opened: XP_E_STATE without a client and while that channel is OPENING or
 * OPEN. XP_E_ARGUMENT, before a row is read: null, an unknown kind, a row_size that is not the kind's XP_ROW_*, a
 * row_count of 0 or above XP_MAX_TABLE_ROWS.
 * What the rows say is judged when GAME opens: if a kind is missing or doesn't fit, the channel ends with
 * XP_REASON_INTERNAL before anything is sent, and the log names the kind. */
XP_API int32_t XP_CALL xp_set_tables(uint32_t kind, uint32_t row_size, uint32_t row_count, const void* rows) XP_NOEXCEPT;

/* ---- channels ---- */

/* XP_CHANNEL_REALM: needs an open BNET channel. XP_CHANNEL_GAME: goes to the game of the last good answer to a join on
 * the realm channel; each join is good for one opening, and without one the channel ends with
 * XP_REASON_NO_ENDPOINT. XP_E_STATE while the channel is OPENING or OPEN.
 * XP_CHANNEL_BNET is opened by xp_sign_in only: XP_E_ARGUMENT. */
XP_API int32_t XP_CALL xp_open_channel(int32_t channel) XP_NOEXCEPT;
/* Returns at once. Frames already taken by xp_send still go out if the connection allows it; waiting ones to read are
 * dropped. A closed BNET channel ends REALM too, never GAME. Good in every state. */
XP_API int32_t XP_CALL xp_close_channel(int32_t channel) XP_NOEXCEPT;
XP_API int32_t XP_CALL xp_get_channel(int32_t channel, xp_channel_info* out) XP_NOEXCEPT;

/* One whole frame, copied into the queue:
 *   BNET   FF id size:u16 body, the size with these 4 bytes
 *   REALM  id body, without the size
 *   GAME   a 1.14d client message
 * XP_E_ENDED on an ENDED channel, XP_E_STATE on one that is CLOSED or OPENING. */
XP_API int32_t XP_CALL xp_send(int32_t channel, const uint8_t* frame, uint32_t size) XP_NOEXCEPT;
/* The next whole frame, in the order the engine has to take it. Waits up to timeout_ms, 0 for not at all, at most
 * 1000; *size is always set. A thread that waits is woken when the channel ends or is closed. XP_E_STATE while the
 * channel is CLOSED or OPENING. */
XP_API int32_t XP_CALL xp_recv(int32_t channel, uint8_t* buffer, uint32_t capacity, uint32_t* size,
                               uint32_t timeout_ms) XP_NOEXCEPT;

/* ---- the app ---- */

#define XP_EVENT_BACKGROUND       1  /* the app is no longer seen; it may be stopped at any time */
#define XP_EVENT_FOREGROUND       2
#define XP_EVENT_NETWORK_CHANGED  3  /* another network or address */
XP_API int32_t XP_CALL xp_notify(int32_t event) XP_NOEXCEPT;

/* The next line for the log, UTF-8 with a zero byte, never a secret. XP_E_EMPTY if there is none. The library keeps the
 * newest 256; *size is the length without the zero byte, which needs room too. Good at any time, also after xp_close. */
XP_API int32_t XP_CALL xp_next_log(char* buffer, uint32_t capacity, uint32_t* size) XP_NOEXCEPT;

/* ---- the charm page's messages on XP_CHANNEL_GAME, both ways:
 *        EC channel:u16 size:u16 payload[size]
 *      The channel is always XP_PAGES_CHANNEL: the library puts the number that the server gave for this game in its place,
 *      and no other mod's message gets here. The payload is that of the server's player-pages, at most 224 bytes. The
 *      library says Hello and judges the Welcome itself; the engine gets Welcome(101), Layout(103) and MoveDone(102), and
 *      sends Move(2) only. ---- */
#define XP_PAGES_CHANNEL      6
#define XP_PAGES_HEADER       5
#define XP_PAGES_MAX_PAYLOAD  224

/* 1: the server of the game on XP_CHANNEL_GAME has the charm page. 0: it has not or refused it, or no game is OPEN. It is
 * known from the moment the channel is OPEN; only a refusing Welcome turns 1 into 0 later. Never below 0. */
XP_API int32_t XP_CALL xp_has_player_pages(void) XP_NOEXCEPT;

#ifdef __cplusplus
}
#endif

#endif /* D2_XPLAY_CLIENT_H */
