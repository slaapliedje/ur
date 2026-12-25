/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Coleco Adam (Z80 / z88dk) — Royal Game of Ur, local-play bring-up.
 *
 * Reuses the portable core (src/common/ur) unchanged; this file is the thin
 * platform layer. It renders a text board through z88dk's console (conio) and
 * reads the Adam keyboard. Vertical layout like the Atari: Light runs up the
 * left column, Dark up the right, the middle column is the shared lane.
 *
 * This first pass is local only (hot-seat + vs the AI). Still to come:
 * FujiNet online (fujinet-adam, same N: protocol as the Atari), SN76489 sound,
 * and TMS9928A colour/sprite polish. Run in MAME (adam) or ADAMEm.
 */
#include <stdint.h>
#include <stdbool.h>
#include <conio.h>          /* text output: cputs/cprintf/gotoxy + colour */
#include <video/tms99x8.h>  /* hardware sprites for the pieces (round tokens) */

#include "ur.h"
#include "ur_game.h"        /* shared local-game controller + plat.h interface */
#include "proto.h"          /* shared wire-protocol codec (cross-platform) */
#include "sound.h"          /* SN76489 sound effects                              */
#include "music.h"          /* the Hurrian Hymn title theme (shared melody)       */
/* Three machines share this layer: the Adam (neither flag), the ColecoVision
 * (-DUR_COLECO) and the MSX1 (-DUR_MSX, src/msx/). Online play: always on the
 * Adam (FujiNet on AdamNet); on the ColecoVision and MSX only in their ONLINE=1
 * builds (-DUR_COLECO_NET: the FujiNet cartridge; -DUR_MSX_NET: FujiNet MSX
 * through MSX-UNAPI). */
#if !defined(UR_COLECO) && !defined(UR_MSX)
#define UR_ADAM 1
#endif
#if defined(UR_ADAM) || defined(UR_COLECO_NET) || defined(UR_MSX_NET)
#define UR_NET 1
#endif
#ifdef UR_NET
#include "fujinet-network.h"/* FujiNet N: device: network_init/open/read/write/... */
#include "fujinet-fuji.h"   /* fuji_*_appkey: persistent profile + lobby handoff   */
#endif
#ifdef UR_COLECO_NET
/* From fujinet-lib's bus/coleco/fujinet-coleco.h, which the 5.1.1 release zip
 * leaves out: true if a FujiNet cartridge speaking our protocol is plugged in. */
extern bool fuji_coleco_present(void);
#endif
#ifdef UR_MSX_NET
/* fujinet-lib's MSX-UNAPI discovery: the slot of the FujiNet implementation,
 * or 0xFF when none is installed (slot 0 is valid). */
extern uint8_t fuji_unapi_slot(void);
#endif

#define LIGHT_CH 'O'        /* Light pieces */
#define DARK_CH  'X'        /* Dark pieces  */
#define ROSE_CH  '*'        /* rosette      */
#define TILE_CH  '.'        /* empty cell   */
#define NO_ROLL  0xFF

/* Left text margin. TMS9928A output overscans on a real TV/CRT — the leftmost
 * ~8px (character column 0) gets eaten — so all HUD/menu/move-list text starts at
 * column TX (=1, i.e. shifted right 8px) to stay on-screen. The board itself sits
 * at columns 8+ and is already clear of the overscan. */
#define TX 1

/*
 * Input on the Adam: keyboard AND ColecoVision controller, polled together.
 *
 * z88dk's `coleco` conio has NO real keyboard: getk() is a stub that always
 * returns 0 ("the Colecovision doesn't have a keyboard"). The Adam *does* have a
 * keyboard, reached through EOS on the AdamNet bus via tschak909's eoslib. The
 * plain eos_read_keyboard() BLOCKS until a key arrives -- which would freeze out
 * the controller -- so get_key() instead drives the async non-blocking pair
 * (eos_start_read_keyboard + a raw-flag poll; see kbd_poll) and reads the
 * controller every loop, returning whichever fires first. A keyboard tap is
 * debounced with settle(): in MAME the EOS read is level-triggered and the game
 * loop outpaces a press, so without it one physical tap satisfies several reads
 * and blows through prompts (the UI therefore says "press").
 *
 * The controller is the SNAPPY path. The Adam and ColecoVision share the same
 * controller ports, read via z88dk's joystick() (= coleco_joypad). joystick(which)
 * returns the keypad ASCII ('1'-'9','0','*','#') in the high byte and the MOVE_*
 * bits in the low byte (which=3 = player-1 keypad+stick); we map keypad digits to
 * the same menu/move-number input the keyboard uses, and FIRE to roll/confirm. The
 * emulated EOS keyboard is laggy under MAME (AdamNet latency), so the joystick
 * sidesteps it entirely -- and the same read also drives the ColecoVision build.
 * (Verified in MAME's `adam` driver: controller keypad -> host numpad, FIRE ->
 * Left Ctrl; both menu select and in-game roll/move work via the controller.)
 */
#include <games.h>
#define CV_FIRE (MOVE_FIRE | MOVE_FIRE2)   /* 0x10 | 0x20 */
/* The controller read. Adam/ColecoVision: joystick(3) = player-1 keypad (high
 * byte) + stick (low byte). MSX: joystick(2) = joystick port 1, stick + triggers
 * only (high byte 0); its keyboard (cursor keys, digits, SPACE, RETURN) comes
 * through the BIOS key buffer instead -- see kbd_poll() below. */
#ifdef UR_MSX
#define PAD_READ() ((unsigned int)joystick(2))
#else
#define PAD_READ() joystick(3)
#endif
#ifdef UR_MSX
#include <conio.h>          /* getk(): non-blocking BIOS key read (CHSNS/CHGET) */
/* The MSX BIOS keeps a key buffer, so a press is never lost or repeated: no
 * background read to start and no settle() debounce. */
#define eos_start_read_keyboard() ((void)0)
#define kbd_poll() ((unsigned char)getk())
#define KBD_SETTLE() ((void)0)
#define K_UP    30          /* MSX cursor-key codes */
#define K_DOWN  31
#define K_LEFT  29
#define K_RIGHT 28
#else
#define KBD_SETTLE() settle()
#endif
#ifdef UR_ADAM
#include <arch/z80.h>       /* AsmCall + Z80_registers: raw-flag non-blocking kbd poll */
extern unsigned char eos_read_keyboard(void);       /* blocking read (text entry)      */
extern unsigned char eos_start_read_keyboard(void); /* kick off a background read      */
#endif

/* Busy-wait ~0.4s on a 3.58MHz Z80 so a tap releases before the next read
 * (debounce). In MAME the EOS keyboard read is level-triggered -- it returns
 * the key for as long as it is held -- and the game loop is far faster than a
 * keypress, so without this a single press would satisfy several reads and blow
 * through prompts. ~2 passes measured ~0.4s in MAME: longer than a normal tap,
 * short enough to stay responsive. Real Adam hardware queues one keycode per
 * press, so this is a no-op there. A volatile sink keeps the loop from being
 * optimized away. (No usable free-running timer here.) */
#define SETTLE_PASSES 2u

static volatile uint16_t g_sink;
static uint16_t g_seed = 0xACE1u;   /* RNG entropy accumulator (folded from input) */

static void settle(void)
{
    uint16_t i, j;
    for (j = 0; j < SETTLE_PASSES; j++)
        for (i = 0; i < 60000u; i++)
            g_sink = i;                     /* volatile store: not optimizable */
}

/* Wait for a printable keypress, debounce it, and return it. Non-printable
 * results (EOS error/status codes < 0x20 and special SmartKeys >= 0x80) are
 * skipped. Each key is folded into the RNG seed (seeded at the first roll). */
#ifdef UR_COLECO
/* Controller input: a keypad digit returns '1'-'9'; FIRE returns RETURN (used by
 * the "press a key" prompts). Polls until release then press, so one tap = one key. */
static unsigned char get_key(void)
{
    unsigned int r;
    unsigned char kp;
    do { r = PAD_READ(); g_seed += 0x9E37u; }     /* wait for release  */
    while ((r >> 8) || (r & CV_FIRE));
    for (;;) {                                          /* wait for a press  */
        r = PAD_READ();
        g_seed += 0x9E37u;
        kp = (unsigned char)(r >> 8);
        if (kp >= '1' && kp <= '9') { g_seed = (uint16_t)(g_seed * 31u + kp); return kp; }
        if (r & CV_FIRE)            { g_seed = (uint16_t)(g_seed * 31u + 1);  return '\r'; }
    }
}
#elif defined(UR_MSX)
/* MSX: the keyboard (digits, SPACE/RETURN = confirm) or joystick port 1 FIRE.
 * The BIOS buffers keys, so one press = one key. */
static unsigned char get_key(void)
{
    unsigned int r;
    unsigned char k;
    do { r = PAD_READ(); g_seed += 0x9E37u; } while (r & CV_FIRE);   /* release */
    for (;;) {
        g_seed += 0x9E37u;
        k = kbd_poll();
        if (k == 13 || k == ' ') { g_seed = (uint16_t)(g_seed * 31u + 1); return '\r'; }
        if (k > ' ' && k < 0x7F) { g_seed = (uint16_t)(g_seed * 31u + k); return k; }
        r = PAD_READ();
        if (r & CV_FIRE)         { g_seed = (uint16_t)(g_seed * 31u + 1); return '\r'; }
    }
}
#else
/* Non-blocking keyboard poll. eos_read_keyboard() BLOCKS, which would freeze out
 * the joystick, so we drive the async pair by hand: eos_start_read_keyboard() kicks
 * off a background read (above the loop), then this checks the AdamNet result via
 * the 0xFC4B EOS entry — honouring the CARRY flag (read finished) and ZERO flag (no
 * error -> A holds the key) that the eos_end_read_keyboard() wrapper throws away.
 * Returns the key, or 0 when nothing has arrived yet (NAK auto-reissues the read). */
static unsigned char kbd_poll(void)
{
    Z80_registers r;
    AsmCall(0xFC4B, &r, REGS_ALL, REGS_ALL);        /* eos_end_read_keyboard, raw flags */
    if ((r.Bytes.F & 0x01) && (r.Bytes.F & 0x40))   /* C: finished, Z: no error          */
        return r.Bytes.A;                           /* -> the key just read              */
    return 0;                                        /* still pending / NAK               */
}

/* Adam: poll BOTH the joystick and the keyboard, returning whichever fires first. */
static unsigned char get_key(void)
{
    unsigned int r;
    unsigned char kp, k;

    /* Debounce: wait for any held controller button to release (one tap = one key). */
    do { r = PAD_READ(); g_seed += 0x9E37u; }
    while ((r >> 8) || (r & CV_FIRE));

    eos_start_read_keyboard();                       /* begin a background keyboard read */
    for (;;) {
        /* Controller — snappy hardware read (same path as the ColecoVision). */
        r = PAD_READ();
        g_seed += 0x9E37u;
        kp = (unsigned char)(r >> 8);
        if (kp >= '1' && kp <= '9') { g_seed = (uint16_t)(g_seed * 31u + kp); return kp; }
        if (r & CV_FIRE)            { g_seed = (uint16_t)(g_seed * 31u + 1);  return '\r'; }

        /* Keyboard — non-blocking AdamNet poll; accept printable keys only. */
        k = kbd_poll();
        if (k >= 0x20 && k < 0x7F) {
            g_seed = (uint16_t)(g_seed * 31u + k);
            settle();                               /* let the tap release (debounce) */
            return k;
        }
    }
}
#endif

/* Title music: the Hurrian Hymn, played once at boot. Skippable — the controller
 * (any keypad digit or FIRE), and on the Adam the keyboard too, ends it early so
 * the player can go straight to the menu. Drives SN76489 channel 0 (sfx-free on
 * the menu). Shared by the Adam and ColecoVision builds. */
static bool g_played_music = false;
static void play_hymn(void)
{
    uint16_t i;
    unsigned int r;
    if (g_played_music) return;       /* only on the first menu (not every return) */
    g_played_music = true;
    snd_silence();                     /* kill any boot-state PSG drone on other channels */
#ifndef UR_COLECO
    eos_start_read_keyboard();         /* begin a background keyboard read (skip) */
#endif
    for (i = 0; i < ur_hymn_len; i++) {
        r = PAD_READ();
        if ((r >> 8) || (r & CV_FIRE)) break;        /* controller skip */
#ifndef UR_COLECO
        if (kbd_poll() >= 0x20) break;               /* keyboard skip (Adam) */
#endif
        adam_music_note(ur_hymn[i].note, ur_hymn[i].dur);
    }
    snd_silence();
}

/* plat.h: confirm wait, roll sound, result sound, RNG entropy (folded from input
 * timing in get_key). The shared controller (ur_game.c) owns the turn loop; the
 * Adam has no dice animation or token glide. */
void plat_wait(void) { get_key(); }
void plat_roll(unsigned char roll) { (void)roll; sfx_roll(); }
void plat_sfx_result(const ur_move_result *res) { sfx_for_result(res); }
uint16_t plat_seed(void) { return g_seed; }
void plat_animate(unsigned char player, unsigned char from, unsigned char to)
{ (void)player; (void)from; (void)to; }

/* plat.h: choose the AI difficulty (keypad 1/2/3, or FIRE = Normal). (Colour
 * macros are defined later in the file, so this prompt is plain text.) */
uint8_t plat_pick_level(void)
{
    unsigned char k;
    clrscr();
    gotoxy(TX,1); cputs("Difficulty");
    gotoxy(TX,4); cputs("1) Easy");
    gotoxy(TX,5); cputs("2) Normal");
    gotoxy(TX,6); cputs("3) Hard");
#ifdef UR_MSX
    gotoxy(TX,8); cputs("Keys 1-3");
#else
    gotoxy(TX,8); cputs("Keypad 1-3");
#endif
    for (;;) {
        k = get_key();
        if (k >= '1' && k <= '3') return (unsigned char)(k - '1');
        if (k == '\r')            return UR_AI_NORMAL;
    }
}

/* Path position (1..14) -> board cell. HORIZONTAL (like the SMS/Atari/C64): row
 * 0=Light, 1=shared, 2=Dark; cols 0..7. False if off-board. */
static bool pos_to_cell(unsigned char player, unsigned char pos,
                        unsigned char *row, unsigned char *col)
{
    if (pos < 1 || pos > 14)
        return false;
    if (pos <= 4)       { *row = player ? 2 : 0; *col = (unsigned char)(4 - pos); }
    else if (pos <= 12) { *row = 1;              *col = (unsigned char)(pos - 5); }
    else                { *row = player ? 2 : 0; *col = (pos == 13) ? 7 : 6; }
    return true;
}

static unsigned char count_at(unsigned char pl, unsigned char pos)
{
    unsigned char i, n = 0;
    for (i = 0; i < UR_PIECES; i++)
        if (ur_g.piece[pl][i] == pos)
            n++;
    return n;
}

/* Board geometry (char cells, 8px each). HORIZONTAL board: 8 cols x 3 rows of
 * 3x3-char (24x24) squares, centred: cols 4..27 (clear of the ~8px a real CRT
 * crops at the left), rows 5..13. Trays on rows 3 and 15, HUD above, moves below. */
static unsigned char cellx(unsigned char col) { return (unsigned char)(4 + col * 3); }
static unsigned char celly(unsigned char row) { return (unsigned char)(5 + row * 3); }
#define LTRAY_Y 3
#define DTRAY_Y 15
#define MOVE_Y  16          /* move list rows 16..22 */
/* H-shape: shared middle row spans all cols; private rows skip the bridge (4-5). */
static bool cell_exists(unsigned char row, unsigned char col)
{
    return row == 1 || col <= 3 || col >= 6;
}

/* conio colours map to TMS9928A inks (see conio_map_colour): BLUE -> dark blue
 * (lapis), YELLOW -> light yellow (gold), LIGHTGREEN -> light green, WHITE.
 * Board cells are drawn as 2x2-char (16x16px) colour squares so they match the
 * 16x16 token sprites that sit on them. */
#define COL_BG      BLACK       /* black field: the lapis squares stand out on it */
#define COL_TITLE   YELLOW      /* gold */
#define COL_LABEL   WHITE

/* ---- carved board squares (Graphics II) ------------------------------------ *
 * Mode II gives every screen cell its own pattern and every 8-pixel line its own
 * two colours. Each 24x24 square is 3x3 chars written straight into the pattern
 * table (0x0000) and colour table (0x2000) from board_glyphs.h, generated by
 * tools/tms-board-glyphs.py: lapis tiles framed and inlaid in one motif colour
 * (white studs, gold eye, gold rosette), white Light / black Dark tokens, and
 * the same five on a green body for the selected move's landing square. */
#include "board_glyphs.h"
#define SET_DOTS 0
#define SET_EYE  1
#define SET_ROSE 2
#define SET_TOKL 3
#define SET_TOKD 4
#define SET_SEL  5            /* + this = the same square on a green body */

/* Write one 8x8 char's pattern + colour bytes at screen (x,y). */
static void put_char8(unsigned char x, unsigned char y,
                      const unsigned char *pat, const unsigned char *col)
{
    unsigned int a = (unsigned int)(y >> 3) * 0x800u + ((unsigned int)(y & 7) * 32u + x) * 8u;
    vdp_vwrite((void *)pat, a, 8);
    vdp_vwrite((void *)col, a + 0x2000u, 8);
}

static void put_square(unsigned char col, unsigned char row, unsigned char set)
{
    const unsigned char *pat = sq_pat[set], *cl = sq_col[set];
    unsigned char x = cellx(col), y = celly(row), i, j;
    for (j = 0; j < 3; j++)
        for (i = 0; i < 3; i++, pat += 8, cl += 8)
            put_char8((unsigned char)(x + i), (unsigned char)(y + j), pat, cl);
}

/* Pieces are charset donut tokens now (horizontal board — see draw_board), so no
 * hardware sprites for the board. Players are named by colour in the HUD. */
#define SPR_LIGHT_C   WHITE                 /* conio text colour for "Light" */
#define SPR_DARK_C    LIGHTGRAY             /* conio text colour for "Dark"  */
#define SPR_END_Y     209           /* stored y becomes 0xD0: sprite-list end */

/* Hide all sprites (used on the menu / non-board screens). */
static void hide_sprites(void)
{
    vdp_put_sprite_16(0, 0, SPR_END_Y, 0, 0);
}

/* Is (row,col) a rosette square? */
/* HORIZONTAL board: rosettes are the corners of the private lanes + the centre of
 * the shared lane (the authentic Standard-of-Ur layout, matching the SMS). */
static bool is_rosette_cell(unsigned char row, unsigned char col)
{
    return (row != 1 && (col == 0 || col == 6)) || (row == 1 && col == 3);
}

/* What sits on a square: its token if any, else its inlay. */
static unsigned char cell_set(unsigned char row, unsigned char col)
{
    unsigned char pl, i, rr, cc;
    for (pl = 0; pl < UR_NUM_PLAYERS; pl++)
        for (i = 0; i < UR_PIECES; i++)
            if (pos_to_cell(pl, ur_g.piece[pl][i], &rr, &cc) && rr == row && cc == col)
                return pl ? SET_TOKD : SET_TOKL;
    if (is_rosette_cell(row, col)) return SET_ROSE;
    return row == 1 ? SET_EYE : SET_DOTS;
}

void plat_draw(unsigned char roll, const char *msg)
{
    unsigned char row, col, pl, k, n;

    hide_sprites();                     /* board tokens are charset now, not sprites */
    textbackground(COL_BG);
    clrscr();
    textcolor(COL_TITLE); gotoxy(TX,0); cputs("Royal Game of Ur");

    /* Carved, inlaid squares (the H-shape cut-away is simply not drawn), each
     * showing its token if a piece sits there. */
    for (row = 0; row < 3; row++)
        for (col = 0; col < 8; col++)
            if (cell_exists(row, col))
                put_square(col, row, cell_set(row, col));

    /* Off-board trays as beads: Light above the board, Dark below; waiting pieces
     * from the left, borne-off pieces from the right. */
    for (pl = 0; pl < UR_NUM_PLAYERS; pl++) {
        unsigned char y = pl ? DTRAY_Y : LTRAY_Y;
        const unsigned char *bp = pl ? bead_d_pat : bead_l_pat;
        const unsigned char *bc = pl ? bead_d_col : bead_l_col;
        n = count_at(pl, UR_POS_START);
        for (k = 0; k < n; k++) put_char8((unsigned char)(4 + k * 2), y, bp, bc);
        n = (unsigned char)ur_score(&ur_g, pl);
        for (k = 0; k < n; k++) put_char8((unsigned char)(27 - k * 2), y, bp, bc);
    }

    /* HUD above the board: whose turn, and the roll. */
    textbackground(COL_BG);
    textcolor(COL_LABEL); gotoxy(TX,1); cputs("Turn: ");
    textcolor(ur_g.turn ? SPR_DARK_C : SPR_LIGHT_C);
    cputs(ur_g.turn ? "Dark " : "Light");
    if (roll != NO_ROLL) {
        textcolor(COL_TITLE); gotoxy(16,1); cprintf("Roll: %u", roll);
    }
    if (msg) { textcolor(COL_LABEL); gotoxy(TX,23); cputs(msg); }
}

/* ---- move chooser: destination highlight + capture markers + stick/keypad --- *
 * Feedback-driven parity with the Atari/5200: the move list shows a "CAP" marker
 * when a move would capture; a gold ">" cursor walks the list; and the DESTINATION
 * square is highlighted on the board. Input is BOTH the keypad (a digit picks a
 * move directly) AND the joystick (LEFT/UP = prev, RIGHT/DOWN = next, FIRE =
 * confirm) — read from the same PAD_READ() word on the Adam and the ColecoVision
 * (the Adam additionally accepts its keyboard digits). */

/* Is an opponent piece sitting on `pos`? (drives the "CAP" move marker) */
static bool opp_on(unsigned char player, unsigned char pos)
{
    return count_at((unsigned char)(1 - player), pos) > 0;
}

/* The selected move's landing square is redrawn on a green body. */
static unsigned char g_hi = 0xFF;   /* packed row*8+col of the highlighted dest cell, or 0xFF */

/* Redraw the move list marking `sel` (gold ">"), and highlight sel's destination
 * square (un-highlighting the previous one). */
static void choice_show(unsigned char player, const unsigned char *srcs,
                        unsigned char nsrc, unsigned char sel, unsigned char roll)
{
    unsigned char i, pos, dest, rr, cc;

    if (g_hi != 0xFF) {                          /* restore the previous highlight */
        put_square((unsigned char)(g_hi & 7), (unsigned char)(g_hi >> 3),
                   cell_set((unsigned char)(g_hi >> 3), (unsigned char)(g_hi & 7)));
        g_hi = 0xFF;
    }
    for (i = 0; i < nsrc; i++) {
        pos  = srcs[i];
        dest = (unsigned char)(pos + roll);
        gotoxy(TX,(unsigned char)(MOVE_Y + i));
        textcolor(i == sel ? COL_TITLE : COL_LABEL);
        cputc(i == sel ? '>' : ' ');
        if (pos == UR_POS_START) cprintf("%u) ent->%u", i + 1, dest);
        else                     cprintf("%u) %u->%u", i + 1, pos, dest);
        if (dest == UR_POS_HOME)                             cputs(" H  ");
        else if (ur_is_rosette(dest))                        cputs(" *  ");
        else if (ur_is_shared(dest) && opp_on(player, dest)) cputs(" CAP");
        else                                                 cputs("    ");
    }
    pos  = srcs[sel];
    dest = (unsigned char)(pos + roll);
    if (pos_to_cell(player, dest, &rr, &cc)) {   /* on-board dest -> highlight it */
        put_square(cc, rr, (unsigned char)(cell_set(rr, cc) + SET_SEL));
        g_hi = (unsigned char)(rr * 8 + cc);
    }
}

/* Non-blocking chooser input, edge-triggered on the controller (one event per
 * press). Returns '1'..'9' (digit pick), 'P'/'N' (prev/next), '\r' (FIRE), or 0. */
static unsigned char g_held = 0;
static unsigned char choose_poll(void)
{
    unsigned int  r  = PAD_READ();
    unsigned char kp = (unsigned char)(r >> 8);
    unsigned char lo = (unsigned char)(r & 0xFF);
#ifndef UR_COLECO
    unsigned char k;
#endif
    g_seed += 0x9E37u;

    if (g_held) {                                /* wait for a full release first */
        if (!kp && !(lo & (MOVE_LEFT | MOVE_RIGHT | MOVE_UP | MOVE_DOWN | CV_FIRE)))
            g_held = 0;
        return 0;
    }
    if (kp >= '1' && kp <= '9')        { g_held = 1; return kp; }
    if (lo & CV_FIRE)                  { g_held = 1; return '\r'; }
    if (lo & (MOVE_LEFT | MOVE_UP))    { g_held = 1; return 'P'; }
    if (lo & (MOVE_RIGHT | MOVE_DOWN)) { g_held = 1; return 'N'; }
#ifndef UR_COLECO
    k = kbd_poll();                              /* Adam/MSX: keyboard digits too */
    if (k >= '1' && k <= '9') { g_seed = (uint16_t)(g_seed * 31u + k); KBD_SETTLE(); return k; }
#ifdef UR_MSX
    if (k == 13 || k == ' ')       return '\r';
    if (k == K_UP || k == K_LEFT)  return 'P';
    if (k == K_DOWN || k == K_RIGHT) return 'N';
#endif
#endif
    return 0;
}

/* Show the legal moves (deduped by source) with CAP markers + a selection cursor
 * + a board destination highlight; drive it with the keypad AND the joystick.
 * Returns the chosen piece index, or -1 if there is no legal move. */
int8_t plat_choose_move(unsigned char player, unsigned char roll)
{
    unsigned char pieces[UR_PIECES], srcs[UR_PIECES];
    unsigned char count, nsrc, i, j, pos, sel, a;
    unsigned int  hold;
    bool seen;

    count = ur_legal_moves(&ur_g, player, roll, pieces);
    if (count == 0)
        return -1;

    nsrc = 0;
    for (i = 0; i < count; i++) {
        pos = ur_g.piece[player][pieces[i]];
        seen = false;
        for (j = 0; j < nsrc; j++)
            if (srcs[j] == pos) { seen = true; break; }
        if (!seen)
            srcs[nsrc++] = pos;
    }

    g_hi = 0xFF;                                 /* board freshly drawn: no highlight yet */
    sel  = 0;
    choice_show(player, srcs, nsrc, sel, roll);
#ifdef UR_MSX
    textcolor(COL_TITLE); gotoxy(TX,23); cputs("Arrows+SPACE or 1-N ");
#else
    textcolor(COL_TITLE); gotoxy(TX,23); cputs("Stick+FIRE or 1-N   ");
#endif

    /* Drain input still held from the roll confirm (don't take it as move 1). */
    do { hold = PAD_READ(); }
    while ((hold >> 8) || (hold & (MOVE_LEFT | MOVE_RIGHT | MOVE_UP | MOVE_DOWN | CV_FIRE)));
    g_held = 0;
#ifndef UR_COLECO
    eos_start_read_keyboard();                   /* kick a background keyboard read (Adam) */
#endif

    for (;;) {
        a = choose_poll();
        if (a == 0) continue;
        if (a >= '1' && a < (unsigned char)('1' + nsrc)) { sel = (unsigned char)(a - '1'); break; }
        if (a == '\r') break;
        if (a == 'P')      { sel = (unsigned char)((sel + nsrc - 1) % nsrc); choice_show(player, srcs, nsrc, sel, roll); }
        else if (a == 'N') { sel = (unsigned char)((sel + 1) % nsrc);        choice_show(player, srcs, nsrc, sel, roll); }
    }

    if (g_hi != 0xFF) {                          /* clear the highlight before the move applies */
        put_square((unsigned char)(g_hi & 7), (unsigned char)(g_hi >> 3),
                   cell_set((unsigned char)(g_hi >> 3), (unsigned char)(g_hi & 7)));
        g_hi = 0xFF;
    }

    pos = srcs[sel];
    for (i = 0; i < count; i++)
        if (ur_g.piece[player][pieces[i]] == pos)
            return (int8_t)pieces[i];
    return (int8_t)pieces[0];
}

/* The turn loop now lives in the shared controller (src/common/ur_game.c). */

#ifdef UR_NET   /* ---- networking: the Adam, and the ColecoVision ONLINE=1 build ---- */
/* ---- online mode (FujiNet N:TCP, server-authoritative, cross-platform) ------
 *
 * Speaks the SAME wire protocol (src/common/proto) as the Atari build, so the
 * Adam joins the SAME games on the server and cross-plays with Atari (and future
 * C64/Apple II) clients. Needs a real FujiNet on the AdamNet bus -- MAME has no
 * FujiNet emulation, so network_init() just fails gracefully under the emulator.
 */
#define UR_DEFAULT_HOST "thefnords.com"
static char     g_host[33] = UR_DEFAULT_HOST;        /* server host (configurable) */
#if defined(UR_COLECO)
static char     g_name[UR_NAME_LEN + 1] = "COLECO";  /* player name for JOIN       */
#elif defined(UR_MSX)
static char     g_name[UR_NAME_LEN + 1] = "MSX";     /* player name for JOIN       */
#else
static char     g_name[UR_NAME_LEN + 1] = "ADAM";    /* player name for JOIN       */
#endif
static char     g_net_url[48];
static uint16_t g_wins = 0;                          /* kept for appkey-blob parity */
static bool     g_loaded = false;                    /* profile pulled from appkey? */

/* FujiNet AppKeys (same IDs/layout as the Atari build, so the profile blob is
 * interchangeable). Creator 0x5552 = 'UR'. The lobby leaves the chosen server's
 * URL in creator 0x0001 / app 1 / key = our lobby appkey (6). */
#define UR_CREATOR_ID    0x5552u
#define UR_APP_ID        0x01
#define UR_KEY_PROFILE   0x00
#define UR_LOBBY_CREATOR 0x0001u
#define UR_LOBBY_APP     0x01
#define UR_LOBBY_APPKEY  0x06

/* Is there a FujiNet to talk to? On the ColecoVision the cartridge says so at
 * once through its mailbox magic; without this check every call to a missing
 * cart would spin until its timeout. The Adam has no cheap check (network_init
 * fails gracefully on its own). */
#if defined(UR_COLECO)
#define NET_CHECK(fail) do { if (!fuji_coleco_present()) fail; } while (0)
#elif defined(UR_MSX)
#define NET_CHECK(fail) do { if (fuji_unapi_slot() == 0xFF) fail; } while (0)
#else
#define NET_CHECK(fail) do { } while (0)
#endif

static char *url_append(char *d, const char *s) { while (*s) *d++ = *s++; return d; }

static void build_net_url(void)
{
    char *p = g_net_url;
    p = url_append(p, "N:TCP://");
    p = url_append(p, g_host);
    p = url_append(p, ":1234/");
    *p = 0;
}

/* Small spin between network polls so we don't hammer the AdamNet bus. */
static void net_delay(void)
{
    volatile uint16_t i;
    for (i = 0; i < 4000u; i++) { /* spin */ }
}

#ifndef UR_COLECO
static bool is_host_char(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '.' || c == '-';
}
#endif

/* ---- persistent profile + lobby handoff (FujiNet AppKey) ----------------- *
 * All of these talk to the FujiNet, so they are only ever called from the
 * online/settings paths (never at boot) -- on a FujiNet-less machine they would
 * block like network_init(). Blob layout matches the Atari build exactly:
 * name[UR_NAME_LEN] (NUL-padded) + wins(2) + hostlen(1) + host[]. */
static bool profile_load(void)
{
    uint8_t  buf[MAX_APPKEY_LEN + 2];
    uint16_t cnt = 0;
    unsigned char i, n;

    NET_CHECK(return false);
    fuji_set_appkey_details(UR_CREATOR_ID, UR_APP_ID, DEFAULT);
    if (!fuji_read_appkey(UR_KEY_PROFILE, &cnt, buf) || cnt < UR_NAME_LEN + 2)
        return false;
    n = 0;
    for (i = 0; i < UR_NAME_LEN; i++) {
        char ch = (char)buf[i];
        if (ch == 0) break;
        if ((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == ' ')
            g_name[n++] = ch;
    }
    while (n > 0 && g_name[n - 1] == ' ') n--;
    g_name[n] = 0;
    g_wins = (uint16_t)(buf[UR_NAME_LEN] | ((uint16_t)buf[UR_NAME_LEN + 1] << 8));
    if (cnt >= UR_NAME_LEN + 3) {
        unsigned char hl = buf[UR_NAME_LEN + 2];
        if (hl > 0 && hl <= 32 && (uint16_t)(UR_NAME_LEN + 3 + hl) <= cnt) {
            for (i = 0; i < hl; i++)
                g_host[i] = (char)buf[UR_NAME_LEN + 3 + i];
            g_host[hl] = 0;
        }
    }
    return true;
}

static void profile_save(void)
{
    uint8_t buf[UR_NAME_LEN + 3 + 32];
    unsigned char hl = 0, nl = 0, i;
    NET_CHECK(return);
    while (g_name[nl] && nl < UR_NAME_LEN) nl++;
    for (i = 0; i < UR_NAME_LEN; i++)
        buf[i] = (i < nl) ? (uint8_t)g_name[i] : 0;
    buf[UR_NAME_LEN]     = (uint8_t)(g_wins & 0xFF);
    buf[UR_NAME_LEN + 1] = (uint8_t)(g_wins >> 8);
    while (g_host[hl] && hl < 32) hl++;
    buf[UR_NAME_LEN + 2] = hl;
    for (i = 0; i < hl; i++)
        buf[UR_NAME_LEN + 3 + i] = (uint8_t)g_host[i];
    fuji_set_appkey_details(UR_CREATOR_ID, UR_APP_ID, DEFAULT);
    fuji_write_appkey(UR_KEY_PROFILE, (uint16_t)(UR_NAME_LEN + 3 + hl), buf);
}

/* If the FujiNet lobby launched us, it left the chosen server's URL in its
 * handoff AppKey. Parse the host out (e.g. "tcp://host:1234/") into g_host. */
static bool lobby_host_from_appkey(void)
{
    uint8_t  buf[MAX_APPKEY_LEN + 2];
    uint16_t cnt = 0;
    unsigned char i, j, start = 0;
    bool found = false;

    NET_CHECK(return false);
    fuji_set_appkey_details(UR_LOBBY_CREATOR, UR_LOBBY_APP, DEFAULT);
    if (!fuji_read_appkey(UR_LOBBY_APPKEY, &cnt, buf) || cnt == 0)
        return false;
    for (i = 0; (uint16_t)(i + 2) < cnt; i++)
        if (buf[i] == ':' && buf[i + 1] == '/' && buf[i + 2] == '/') {
            start = (unsigned char)(i + 3); found = true; break;
        }
    if (!found) return false;
    j = 0;
    for (i = start; i < cnt && j < 32; i++) {
        if (buf[i] == ':' || buf[i] == '/') break;
        g_host[j++] = (char)buf[i];
    }
    if (j == 0) return false;
    g_host[j] = 0;
    return true;
}

#ifndef UR_COLECO
/* Blocking key read for text entry: unlike get_key() it does NOT filter to
 * printable, so it also returns RETURN (0x0D) and DELETE. Same settle debounce. */
#ifdef UR_MSX
static unsigned char get_raw_key(void)
{
    unsigned char k;
    while ((k = kbd_poll()) == 0) { }
    return k;
}
#else
static unsigned char get_raw_key(void)
{
    unsigned char k = eos_read_keyboard();
    settle();
    return k;
}
#endif

/* Edit a string (A-Z/0-9/space for names; host chars for hosts), RETURN ends,
 * DELETE/backspace erases. Upper-cases names. */
static void edit_field(char *dst, unsigned char maxlen, const char *title,
                       bool host)
{
    char tmp[34];
    unsigned char len = 0, k;
    unsigned char c;

    while (dst[len] && len < maxlen) { tmp[len] = dst[len]; len++; }
    tmp[len] = 0;

    textbackground(COL_BG); clrscr();
    textcolor(COL_TITLE); gotoxy(TX,0); cputs(title);
    textcolor(COL_LABEL);
    gotoxy(TX,2); cputs("Type, then RETURN.");
    gotoxy(TX,3); cputs("DELETE = back.");

    for (;;) {
        gotoxy(TX,6); cputs("> "); cputs(tmp); cputc('_');
        for (k = (unsigned char)(len + 3); k < maxlen + 4; k++) cputc(' ');
        c = get_raw_key();
        if (c == 0x0D || c == 0x0A) break;                 /* RETURN */
        if ((c == 0x08 || c == 0x7F || c == 0x97) && len) { /* DELETE/backspace */
            tmp[--len] = 0; continue;
        }
        if (len >= maxlen) continue;
        if (host) {
            if (is_host_char((char)c)) { tmp[len++] = (char)c; tmp[len] = 0; }
        } else {
            if (c >= 'a' && c <= 'z') c -= 32;             /* upper-case */
            if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ') {
                tmp[len++] = (char)c; tmp[len] = 0;
            }
        }
    }
    while (len > 0 && tmp[len - 1] == ' ') tmp[--len] = 0;  /* trim trailing */
    for (k = 0; k <= len; k++) dst[k] = tmp[k];
}

static void set_name(void)
{
    edit_field(g_name, UR_NAME_LEN, "Set your name", false);
    g_loaded = true;
    profile_save();             /* persist (needs FujiNet; no-op/blocks without) */
}

static void set_host(void)
{
    edit_field(g_host, 32, "Set server host", true);
    if (g_host[0] == 0) {       /* empty -> restore default */
        const char *d = UR_DEFAULT_HOST; unsigned char i = 0;
        while (*d) g_host[i++] = *d++;
        g_host[i] = 0;
    }
    g_loaded = true;
    profile_save();
}
#else
/* ColecoVision: no keyboard, so the name is dialled in one slot at a time.
 * Stick up/down (or keypad 2/8) steps the letter, left/right (4/6) moves the
 * slot, FIRE or # saves. Edge-triggered: one step per push. */
static const char k_name_chars[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
#define K_NAME_N ((unsigned char)(sizeof k_name_chars - 1))

static unsigned char name_idx(char c)
{
    unsigned char i;
    for (i = 0; i < K_NAME_N; i++)
        if (k_name_chars[i] == c) return i;
    return 0;
}

static void set_name(void)
{
    char tmp[UR_NAME_LEN + 1];
    unsigned char k = 0, i, kp, lo, held = 1, ix;
    unsigned int r;

    for (i = 0; i < UR_NAME_LEN; i++) tmp[i] = ' ';
    for (i = 0; i < UR_NAME_LEN && g_name[i]; i++) tmp[i] = g_name[i];
    tmp[UR_NAME_LEN] = 0;

    hide_sprites();
    textbackground(COL_BG); clrscr();
    textcolor(COL_TITLE); gotoxy(TX,0); cputs("Set your name");
    textcolor(COL_LABEL);
    gotoxy(TX,2); cputs("Stick up/down (2/8): letter");
    gotoxy(TX,3); cputs("Stick left/right (4/6): move");
    gotoxy(TX,4); cputs("FIRE or #: save");

    for (;;) {
        textcolor(COL_TITLE);
        gotoxy(TX,7); cputs("> "); cputs(tmp);
        textcolor(COL_LABEL);
        gotoxy(TX,8); cputs("  ");
        for (i = 0; i < UR_NAME_LEN; i++) cputc(i == k ? '^' : ' ');

        for (;;) {                                  /* wait for one fresh push */
            r  = PAD_READ();
            kp = (unsigned char)(r >> 8);
            lo = (unsigned char)(r & 0xFF);
            if (held) {
                if (!kp && !(lo & (MOVE_LEFT | MOVE_RIGHT | MOVE_UP | MOVE_DOWN | CV_FIRE)))
                    held = 0;
                continue;
            }
            if (kp || (lo & (MOVE_LEFT | MOVE_RIGHT | MOVE_UP | MOVE_DOWN | CV_FIRE))) break;
        }
        held = 1;
        if ((lo & CV_FIRE) || kp == '#') break;
        ix = name_idx(tmp[k]);
        if ((lo & MOVE_UP) || kp == '2')        tmp[k] = k_name_chars[(unsigned char)((ix + 1) % K_NAME_N)];
        else if ((lo & MOVE_DOWN) || kp == '8') tmp[k] = k_name_chars[(unsigned char)((ix + K_NAME_N - 1) % K_NAME_N)];
        else if (((lo & MOVE_LEFT) || kp == '4') && k > 0)                k--;
        else if (((lo & MOVE_RIGHT) || kp == '6') && k < UR_NAME_LEN - 1) k++;
    }

    i = UR_NAME_LEN;
    while (i > 0 && tmp[i - 1] == ' ') i--;          /* trim trailing spaces */
    tmp[i] = 0;
    if (i) for (k = 0; k <= i; k++) g_name[k] = tmp[k];
    g_loaded = true;
    profile_save();
}
#endif

/* Wait for the next STATE snapshot. 1 = got one, 0 = disconnected/error. */
static int8_t read_state(ur_snapshot *snap)
{
    uint8_t  buf[UR_STATE_MSG_LEN];
    uint16_t bw;
    uint8_t  conn, err;
    int16_t  n;

    for (;;) {
        if (network_status(g_net_url, &bw, &conn, &err) != FN_ERR_OK)
            return 0;
        if (bw >= UR_STATE_MSG_LEN)
            break;
        if (conn == 0)
            return 0;
        net_delay();
    }
    n = network_read(g_net_url, buf, UR_STATE_MSG_LEN);
    if (n < (int16_t)UR_STATE_MSG_LEN)
        return 0;
    return ur_proto_decode_state(buf, (uint8_t)n, snap) ? 1 : 0;
}

static void show_seat(const ur_snapshot *snap)
{
    textcolor(snap->seat ? SPR_DARK_C : SPR_LIGHT_C);
    gotoxy(21,0);
    cprintf("You: %s", snap->seat ? "Dark " : "Light");
}

static void online_game(void)
{
    ur_snapshot snap;
    uint8_t cmd[2 + UR_NAME_LEN + 2];
    int8_t picked, rc;

    hide_sprites();
    textbackground(COL_BG); clrscr();
    textcolor(COL_TITLE); gotoxy(TX,0); cputs("The Royal Game of Ur");
    textcolor(COL_LABEL);

#if defined(UR_COLECO)
    if (!fuji_coleco_present()) {
        gotoxy(TX,3); cputs("No FujiNet cartridge found.");
        gotoxy(TX,5); cputs("Key...");
        get_key(); return;
    }
#elif defined(UR_MSX)
    if (fuji_unapi_slot() == 0xFF) {
        gotoxy(TX,3); cputs("No FujiNet found.");
        gotoxy(TX,5); cputs("Key...");
        get_key(); return;
    }
#endif
    if (network_init() != FN_ERR_OK) {
        gotoxy(TX,3); cputs("No FujiNet found. Key...");
        get_key(); return;
    }
    /* FujiNet present: pull the saved profile once, then let a lobby-chosen
     * server override the host, then build the device spec. */
    if (!g_loaded) { profile_load(); g_loaded = true; }
    lobby_host_from_appkey();
    build_net_url();

    if (network_open(g_net_url, OPEN_MODE_RW, 0) != FN_ERR_OK) {
        gotoxy(TX,3); cprintf("Can't reach %s", g_host);
        gotoxy(TX,5); cputs("Key..."); get_key();
        return;
    }
    network_write(g_net_url, cmd, ur_proto_join(cmd, g_name));

    gotoxy(TX,3); cprintf("Connecting to %s", g_host);
    gotoxy(TX,5); cputs("Waiting for an opponent...");
    gotoxy(TX,6); cputs("(computer joins after ~60s)");

    rc = read_state(&snap);
    if (rc == 0) {
        gotoxy(TX,8); cputs("Disconnected. Key...");
        get_key(); network_close(g_net_url); return;
    }

    for (;;) {
        ur_g = snap.state;
        if (snap.flags & UR_FLAG_CAPTURED)     sfx_capture();   /* sound the last move */
        else if (snap.flags & UR_FLAG_SCORED)  sfx_score();
        else if (snap.flags & UR_FLAG_ROSETTE) sfx_rosette();
        if (snap.phase == UR_PHASE_OVER) {
            if (snap.winner == (int8_t)snap.seat) sfx_win();
            plat_draw(NO_ROLL, snap.winner == (int8_t)snap.seat
                                ? "You win! Key..." : "You lose. Key...");
            get_key();
            break;
        }
        if (snap.state.turn != snap.seat) {            /* opponent (or AI) to act */
            plat_draw(snap.phase == UR_PHASE_MOVE ? snap.roll : NO_ROLL,
                       "Opponent's turn...");
            show_seat(&snap);
        } else if (snap.phase == UR_PHASE_ROLL) {      /* our roll */
            plat_draw(NO_ROLL, "Your turn - key to roll");
            show_seat(&snap);
            get_key();
            sfx_roll();
            network_write(g_net_url, cmd, ur_proto_roll(cmd));
        } else {                                       /* our move */
            plat_draw(snap.roll, (const char *)0);
            show_seat(&snap);
            picked = plat_choose_move(snap.seat, snap.roll);
            if (picked >= 0)
                network_write(g_net_url, cmd, ur_proto_move(cmd, (unsigned char)picked));
        }
        rc = read_state(&snap);
        if (rc == 0) { plat_draw(NO_ROLL, "Disconnected. Key..."); get_key(); break; }
    }
    network_close(g_net_url);
}

#endif /* !UR_COLECO (online block) */

#ifdef UR_TMS_TITLE
/* ---- title splash: the PixelLab ziggurat (art/title/SOURCES.md) ------------- *
 * Shown once at boot while the hymn plays; when it ends (or a key/FIRE skips it)
 * the text menu takes over. tools/tms-title.py packs the Graphics II pattern and
 * colour tables (PackBits); runs go straight to VRAM with vdp_vfill and literals
 * with vdp_vwrite. z88dk's mode 2 names each screen cell its own pattern, so the
 * name table needs no change, and the menu's clrscr() redraws the cells after. */
#include "title_pic.h"
static void unpack_vram(const unsigned char *p, unsigned int len, unsigned int addr)
{
    const unsigned char *e = p + len;
    unsigned char n;
    while (p < e) {
        n = *p++;
        if (n < 128) { vdp_vwrite((void *)p, addr, n + 1); p += n + 1; addr += n + 1; }
        else         { vdp_vfill(addr, *p++, n - 126); addr += n - 126; }
    }
}
static void title_splash(void)
{
    hide_sprites();
    textbackground(BLACK);
    clrscr();
    bordercolor(BLACK);
    unpack_vram(title_pat, TITLE_PAT_LEN, 0x0000);   /* pattern generator */
    unpack_vram(title_col, TITLE_COL_LEN, 0x2000);   /* colour table      */
    /* Always seen a moment (~1 s), timed with the music delay: settle() is far
     * longer than its comment says (several seconds a call under sccz80), and
     * three of them kept the splash deaf to input for ~25 s. */
    adam_music_note(MUSIC_REST, 4);
#ifndef UR_COLECO
    /* Drain a key the keyboard may still hold from boot (EOS on the Adam, the
     * BIOS buffer on the MSX): it would skip the hymn, and the splash with it,
     * the instant play_hymn polls the keyboard. */
    eos_start_read_keyboard();
    adam_music_note(MUSIC_REST, 1);
    (void)kbd_poll();
#endif
    play_hymn();                                      /* once; skippable   */
    bordercolor(COL_BG);
}
#endif

int main(void)
{
    unsigned char key;
    unsigned char player;

    bordercolor(COL_BG);            /* lapis border around the screen */
    snd_silence();                  /* kill the SN76489 power-on drone at boot */

#if UR_SNDTEST  /* one-off: play every SFX in sequence (verify the SN76489) */
    textbackground(COL_BG); clrscr();
    textcolor(COL_TITLE); gotoxy(TX,0); cputs("Sound test");
    textcolor(COL_LABEL);
    gotoxy(TX,2); cputs("roll");    sfx_roll();    settle();
    gotoxy(TX,3); cputs("capture"); sfx_capture(); settle();
    gotoxy(TX,4); cputs("rosette"); sfx_rosette(); settle();
    gotoxy(TX,5); cputs("score");   sfx_score();   settle();
    gotoxy(TX,6); cputs("win");     sfx_win();     settle();
    gotoxy(TX,8); cputs("done");
    for (;;) settle();
#endif

#if UR_DEMO   /* boot straight into a representative board for visual iteration */
    ur_init(&ur_g);
    ur_g.piece[0][0] = 2;           /* a Light piece on the board */
    ur_g.piece[0][1] = 7;           /* Light piece on the shared lane */
    ur_g.piece[1][0] = 3;           /* a Dark piece on the board */
    ur_g.piece[1][1] = 8;           /* Dark piece on a central rosette */
    plat_draw(2, "Visual demo");
    plat_choose_move(0, 2);              /* draw the real move list, then block (stable) */
    for (;;) settle();
#endif

#ifdef UR_TMS_TITLE
    title_splash();                 /* the picture + hymn, once at boot */
#endif
    for (;;) {
        hide_sprites();             /* no board tokens on the menu */
        textbackground(COL_BG);
        clrscr();
        textcolor(COL_TITLE); gotoxy(TX,0);  cputs("The Royal Game of Ur");
        textcolor(COL_LABEL); gotoxy(TX,1);  cputs("Ur - Mesopotamia - c.2600 BCE");
#if defined(UR_COLECO) && defined(UR_NET)
        gotoxy(TX,2);  cputs("ColecoVision + FujiNet");
        gotoxy(TX,5);  cputs("1) Two players");
        gotoxy(TX,6);  cputs("2) One player vs computer");
        gotoxy(TX,7);  cputs("3) Online (FujiNet)");
        gotoxy(TX,8);  cputs("4) Set name");
        gotoxy(TX,10); cputs("Keypad 1-4 picks; FIRE rolls.");
        textcolor(COL_LABEL); gotoxy(TX,11); cprintf("name:%s", g_name);
        textcolor(COL_TITLE); gotoxy(TX,13); cputs("Select (1-4):");
#elif defined(UR_MSX) && defined(UR_NET)
        gotoxy(TX,2);  cputs("MSX + FujiNet");
        gotoxy(TX,5);  cputs("1) Two players");
        gotoxy(TX,6);  cputs("2) One player vs computer");
        gotoxy(TX,7);  cputs("3) Online (FujiNet)");
        gotoxy(TX,8);  cputs("4) Set name");
        gotoxy(TX,9);  cputs("5) Set server");
        textcolor(COL_LABEL); gotoxy(TX,11); cprintf("name:%s host:%s", g_name, g_host);
        textcolor(COL_TITLE); gotoxy(TX,13); cputs("Select (1-5):");
#elif defined(UR_MSX)
        gotoxy(TX,2);  cputs("MSX");
        gotoxy(TX,5);  cputs("1) Two players");
        gotoxy(TX,6);  cputs("2) One player vs computer");
        gotoxy(TX,8);  cputs("Keys 1/2; SPACE or FIRE rolls.");
        textcolor(COL_TITLE); gotoxy(TX,13); cputs("Select (1-2):");
#elif defined(UR_COLECO)
        gotoxy(TX,2);  cputs("ColecoVision");
        gotoxy(TX,5);  cputs("1) Two players");
        gotoxy(TX,6);  cputs("2) One player vs computer");
        gotoxy(TX,8);  cputs("Keypad 1/2 picks; FIRE rolls.");
        textcolor(COL_TITLE); gotoxy(TX,13); cputs("Select (1-2):");
#else
        gotoxy(TX,2);  cputs("Coleco Adam");
        gotoxy(TX,5);  cputs("1) Two players");
        gotoxy(TX,6);  cputs("2) One player vs computer");
        gotoxy(TX,7);  cputs("3) Online (FujiNet)");
        gotoxy(TX,8);  cputs("4) Set name");
        gotoxy(TX,9);  cputs("5) Set server");
        textcolor(COL_LABEL); gotoxy(TX,11); cprintf("name:%s host:%s", g_name, g_host);
        textcolor(COL_TITLE); gotoxy(TX,13); cputs("Select (1-5):");
#endif
        /* With thanks to the scholar who reconstructed the rules. */
        textcolor(COL_LABEL);
        gotoxy(TX,22); cputs("Rules by Dr Irving Finkel,");
        gotoxy(TX,23); cputs("British Museum - with thanks.");

        play_hymn();                /* the Hurrian Hymn (once at boot, skippable) */

        /* Read the menu choice (get_key waits for one fresh press and folds it
         * + its timing into the RNG seed; the RNG is seeded at the first roll). */
        key = get_key();
#ifdef UR_NET
        if (key == '3') { online_game(); continue; }   /* cross-platform online */
        if (key == '4') { set_name();    continue; }
#ifndef UR_COLECO
        if (key == '5') { set_host();    continue; }
#endif
#endif
        if (key != '1' && key != '2')
            continue;

        player = ur_run_game(key == '2' ? 1 : 0);   /* shared controller turn loop */

        plat_draw(NO_ROLL, player == 0 ? "Light wins! Key..."
                                        : "Dark wins! Key...");
        get_key();
    }
    return 0;
}
