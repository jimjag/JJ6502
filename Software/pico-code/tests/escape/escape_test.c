#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <pthread.h>
#include <unistd.h>
#include "pico_shim.h"
#include "vga_core.h"

void initVGA(void);
void handleByte(unsigned char);
void sim_feed_6502_byte(unsigned char);
bool getByte(unsigned char *);
void beep(void) {}

extern int esc_state;
extern unsigned char *terminal;
extern unsigned char *const vga_data_array[2];
extern sprite_t *sprites[MAXSPRITES];
extern tile_t *tiles[MAXTILES];
extern volatile char textfgcolor, textbgcolor;
extern volatile bool cursorEnabled;

// Must match vga_fonts.c, which the test does not include.
#define FONTWIDTH 8
#define FONTHEIGHT 16

static int fails;
#define CHECK(c) do { if (!(c)) { printf("check failed: %s (line %d)\n", #c, __LINE__); fails++; } } while (0)

static void feed(const char *s) { for (; *s; s++) handleByte((unsigned char)*s); }

static void clear_vram(void) { memset(vga_data_array[0], 0, SCREENWIDTH * SCREENHEIGHT / 2); }

static double now(void) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

// Parameterless extended commands must terminate on the closing Z and must not
// swallow the next printable character.
static void t_parameterless_terminator(void) {
    const char *seqs[] = { "\x1b[Z8Z", "\x1b[Z9Z", "\x1b[Z10Z", "\x1b[Z11Z",
                           "\x1b[Z17Z", "\x1b[z9Z", "\x1b[zbZ" };
    for (unsigned i = 0; i < sizeof seqs / sizeof *seqs; i++) {
        esc_state = 0;
        feed(seqs[i]);
        if (esc_state != 0) printf("stuck after %s\n", seqs[i] + 1);
        CHECK(esc_state == 0);
    }
    initVGA();
    feed("\x1b[Z9Z" "A");
    CHECK(terminal[0] == 'A');
}

// Forms that already worked must keep working.
static void t_parameterised_forms(void) {
    initVGA();
    feed("\x1b[Z9;0Z");  CHECK(esc_state == 0);
    feed("\x1b[za;Z");   CHECK(esc_state == 0);
    feed("\x1b[Z10;1Z"); CHECK(esc_state == 0);
    feed("\x1b[Z2;13Z"); CHECK(textfgcolor == 13);
    feed("\x1b[Z0;66Z"); CHECK(terminal[0] == 'B');
    feed("\x1b[Z;67Z");  CHECK(terminal[1] == 'C');
}

// Digit strings far past INT_MAX must saturate, not overflow.
static void t_param_saturation(void) {
    initVGA();
    feed("\x1b[Z9;99999999999Z");               CHECK(esc_state == 0);
    feed("\x1b[zFFFFFFFFFFFFFFFF;Z");           CHECK(esc_state == 0);
    feed("\x1b[Z5;99999999999;99999999999;1;99999999999Z");
    CHECK(esc_state == 0);
}

// ESC[Z5: in-range fill is exact; out-of-range start/len never leaves VRAM.
static void t_vram_set(void) {
    initVGA(); clear_vram();
    feed("\x1b[Z5;0;0;17;100Z");                // 100 pixels = 50 bytes of 0x11
    CHECK(vga_data_array[0][0] == 0x11);
    CHECK(vga_data_array[0][49] == 0x11);
    CHECK(vga_data_array[0][50] == 0);
    feed("\x1b[Z5;0;0;255;400000Z");            // len far past the buffer
    feed("\x1b[Z5;0;479;51;400000Z");           // starts on the last row, overruns
    int last = SCREENWIDTH * SCREENHEIGHT / 2 - 1;
    CHECK(vga_data_array[0][last] == 51);
    CHECK(vga_data_array[0][last - SCREENWIDTH / 2] == 255);   // row above untouched by 2nd fill
    feed("\x1b[Z5;99999999999;99999999999;1;10Z");            // start off-screen
    feed("\x1b[Z5;640;480;1;10Z");
}

// ESC[Z4: in-range copy is exact; out-of-range src/dst/len never leaves VRAM.
static void t_vram_copy(void) {
    initVGA(); clear_vram();
    feed("\x1b[Z5;0;0;17;100Z");                // 50 bytes of 0x11 at the top-left
    feed("\x1b[Z4;0;0;0;10;100Z");              // copy them to row 10
    int dst = (10 * SCREENWIDTH) / 2;
    CHECK(vga_data_array[0][dst] == 0x11);
    CHECK(vga_data_array[0][dst + 49] == 0x11);
    CHECK(vga_data_array[0][dst + 50] == 0);
    feed("\x1b[Z4;0;0;0;479;400000Z");          // destination overrun
    feed("\x1b[Z4;0;479;0;0;400000Z");          // source overrun
    feed("\x1b[Z4;99999999999;0;0;0;10Z");      // source off-screen
    feed("\x1b[Z4;0;0;640;480;10Z");            // destination off-screen
}

// A huge rectangle height must be clipped to the screen, not iterated.
static void t_fillrect_clip(void) {
    initVGA(); clear_vram();
    double t0 = now();
    drawFilledRect(0, 0, 10, 2000000000, 5, false);
    CHECK(now() - t0 < 0.5);
    CHECK(vga_data_array[0][0] == 0x55);
    CHECK(vga_data_array[0][(SCREENHEIGHT - 1) * SCREENWIDTH / 2] == 0x55);

    clear_vram();
    drawFilledRect(0, -5, 10, 10, 5, false);    // rows -5..4: five visible
    CHECK(vga_data_array[0][0] == 0x55);
    CHECK(vga_data_array[0][4 * SCREENWIDTH / 2] == 0x55);
    CHECK(vga_data_array[0][5 * SCREENWIDTH / 2] == 0);

    clear_vram();
    t0 = now();
    feed("\x1b[Z24;0;0;10;99999999999;5Z");
    CHECK(now() - t0 < 0.5);
    CHECK(vga_data_array[0][0] == 0x55);
}

static void push(int n) { for (int i = 0; i < n; i++) sim_feed_6502_byte(0xff); }
static bool ring_empty(void) { unsigned char c; return !getByte(&c); }

// Heights over 255 do not fit the stored field: refuse the load, but consume
// the pixel payload so it is not printed as console text.
static void t_sprite_height(void) {
    initVGA();
    push(16 * 300);
    feed("\x1b[Z12;0;16;300Z");
    CHECK(sprites[0] == NULL);
    CHECK(ring_empty());

    push(16 * 256);
    feed("\x1b[Z12;1;16;256Z");
    CHECK(sprites[1] == NULL);
    CHECK(ring_empty());

    push(16 * 255);
    feed("\x1b[Z12;2;16;255Z");
    CHECK(sprites[2] != NULL && sprites[2]->height == 255);
    CHECK(ring_empty());
}

static void t_tile_height(void) {
    initVGA();
    push(16 * 300);
    feed("\x1b[Z18;0;16;300Z");
    CHECK(tiles[0] == NULL);
    CHECK(ring_empty());

    push(16 * 255);
    feed("\x1b[Z18;1;16;255Z");
    CHECK(tiles[1] != NULL && tiles[1]->height == 255);
    CHECK(ring_empty());
}


// The payload is far larger than the 8 KB input ring, so it is fed from a
// thread while the loader drains it.
static void *feeder(void *p) {
    long n = (long)p;
    for (long i = 0; i < n; i++) {
        sim_feed_6502_byte(0xff);
        if ((i & 1023) == 1023) usleep(100);
    }
    return NULL;
}

static void send_with_payload(const char *cmd, long payload) {
    pthread_t t;
    pthread_create(&t, NULL, feeder, (void *)payload);
    feed(cmd);
    pthread_join(t, NULL);
}

// Escape parameters reach 1048575, so the loaders must not wrap them through a
// short before range-checking.
static void t_load_wrap(void) {
    initVGA();
    send_with_payload("\x1b[Z12;4;16;32768Z", 16L * 32768);
    CHECK(sprites[4] == NULL); CHECK(ring_empty());
    send_with_payload("\x1b[Z12;5;16;40000Z", 16L * 40000);
    CHECK(sprites[5] == NULL); CHECK(ring_empty());
    send_with_payload("\x1b[Z12;6;16;65546Z", 16L * 65546);
    CHECK(sprites[6] == NULL); CHECK(ring_empty());

    send_with_payload("\x1b[Z18;4;16;32768Z", 16L * 32768);
    CHECK(tiles[4] == NULL); CHECK(ring_empty());
    send_with_payload("\x1b[Z18;5;16;40000Z", 16L * 40000);
    CHECK(tiles[5] == NULL); CHECK(ring_empty());
    send_with_payload("\x1b[Z18;6;16;65546Z", 16L * 65546);
    CHECK(tiles[6] == NULL); CHECK(ring_empty());

    // 65568 is not 32, so the width is 16 and the payload is 16*4 bytes.
    send_with_payload("\x1b[Z12;7;65568;4Z", 16 * 4);
    CHECK(sprites[7] != NULL && sprites[7]->width == 16); CHECK(ring_empty());
    send_with_payload("\x1b[Z18;7;65568;4Z", 16 * 4);
    CHECK(tiles[7] != NULL && tiles[7]->width == 16); CHECK(ring_empty());
}

// 37/47 are light grey and the bright forms are white, so base + 8 stays a
// valid 4-bit color index.
static void t_sgr_palette(void) {
    feed("\x1b[0m\x1b[37m");    CHECK(textfgcolor == LIGHT_GREY_INT);
    feed("\x1b[47m");           CHECK(textbgcolor == LIGHT_GREY_INT);
    feed("\x1b[97m");           CHECK(textfgcolor == WHITE_INT);
    feed("\x1b[107m");          CHECK(textbgcolor == WHITE_INT);
    feed("\x1b[0m\x1b[1;37m");  CHECK(textfgcolor == WHITE_INT);
    feed("\x1b[0m\x1b[1;31m");  CHECK(textfgcolor == LIGHT_RED_INT);
    feed("\x1b[0m");
    CHECK(textfgcolor == WHITE_INT && textbgcolor == BLACK_INT);
}

// Every nibble of a glyph cell drawn after 97m/107m is a real color.
static void t_sgr_bright_glyph(void) {
    setTextSize(1);             // as the console firmware does
    clear_vram();
    feed("\x1b[0m\x1b[97;44mA\x1b[0m\x1b[31;107mB");
    for (int py = 0; py < FONTHEIGHT; py++) {
        for (int bx = 0; bx < 2 * FONTWIDTH / 2; bx++) {
            unsigned char b = vga_data_array[0][py * SCREENWIDTH / 2 + bx];
            int cell = bx / (FONTWIDTH / 2);
            int ok0 = cell ? RED_INT : WHITE_INT, ok1 = cell ? WHITE_INT : BLUE_INT;
            int lo = b & 0x0f, hi = b >> 4;
            CHECK(lo == ok0 || lo == ok1);
            CHECK(hi == ok0 || hi == ok1);
        }
    }
}

// 7m is a state, not a toggle; colors set while inverse land on the swapped side.
static void t_sgr_inverse(void) {
    feed("\x1b[0m\x1b[32;44m\x1b[7;7m");
    CHECK(textfgcolor == BLUE_INT && textbgcolor == GREEN_INT);
    feed("\x1b[7m");
    CHECK(textfgcolor == BLUE_INT && textbgcolor == GREEN_INT);
    feed("\x1b[31m");
    CHECK(textfgcolor == BLUE_INT && textbgcolor == RED_INT);
    feed("\x1b[0m");
    CHECK(textfgcolor == WHITE_INT && textbgcolor == BLACK_INT);
    feed("\x1b[7m");
    CHECK(textfgcolor == BLACK_INT && textbgcolor == WHITE_INT);
}

// Unsupported 24-bit color: its operands must not be read as SGR codes.
static void t_sgr_truecolor_skipped(void) {
    feed("\x1b[0m\x1b[32;44m\x1b[38;2;0;1;2m");
    CHECK(textfgcolor == GREEN_INT && textbgcolor == BLUE_INT);
    feed("\x1b[48;2;0;1;2m");
    CHECK(textfgcolor == GREEN_INT && textbgcolor == BLUE_INT);
    feed("\x1b[33m");
    CHECK(textfgcolor == YELLOW_INT);
    feed("\x1b[38;5;9m");       CHECK(textfgcolor == LIGHT_RED_INT);
    feed("\x1b[48;5;3m");       CHECK(textbgcolor == YELLOW_INT);
    feed("X");                  CHECK(terminal[0] == 'X');
}

// handleByte() must not undo a cursor visibility change made by the sequence.
static void t_cursor_visibility(void) {
    enableCurs(false);
    feed("\x1b[?25h");          CHECK(cursorEnabled);
    feed("\x1b[?25l");          CHECK(!cursorEnabled);
    feed("A");                  CHECK(!cursorEnabled);
    feed("\x1b[?25h");          CHECK(cursorEnabled);
    feed("B");                  CHECK(cursorEnabled);
    CHECK(terminal[0] == 'A' && terminal[1] == 'B');
}

extern volatile struct scrpos tcurs;
extern struct scrpos maxTcurs;
extern int textrow_size;

#define AT(x_, y_) (tcurs.x == (x_) && tcurs.y == (y_))
static unsigned char cell(int col, int row) { return terminal[row * textrow_size + col]; }
static void put(int col, int row, unsigned char c) { terminal[row * textrow_size + col] = c; }

// tcurs is signed char: large counts must clamp, not wrap.
static void t_move_oversized(void) {
    int mx = maxTcurs.x, my = maxTcurs.y;
    feed("\x1b[999;999H");      CHECK(AT(mx, my));
    feed("\x1b[1;1H\x1b[999C"); CHECK(AT(mx, 0));
    feed("\x1b[999D");          CHECK(AT(0, 0));
    feed("\x1b[999B");          CHECK(AT(0, my));
    feed("\x1b[999A");          CHECK(AT(0, 0));
    feed("\x1b[999E");          CHECK(AT(0, my));
    feed("\x1b[1;5H\x1b[999F"); CHECK(AT(0, 0));
    feed("\x1b[99999999999;99999999999H"); CHECK(AT(mx, my));
    feed("\x1b[1;1HQ");         CHECK(cell(0, 0) == 'Q');
}

static void t_hvp_cha_hpa_vpa(void) {
    int mx = maxTcurs.x, my = maxTcurs.y;
    feed("\x1b[5;10f");         CHECK(AT(9, 4));
    feed("\x1b[f");             CHECK(AT(0, 0));
    feed("\x1b[0;0f");          CHECK(AT(0, 0));
    feed("\x1b[999;999f");      CHECK(AT(mx, my));
    feed("\x1b[3;3H\x1b[20G");  CHECK(AT(19, 2));
    feed("\x1b[G");             CHECK(AT(0, 2));
    feed("\x1b[20G\x1b[0G");    CHECK(AT(0, 2));
    feed("\x1b[999G");          CHECK(AT(mx, 2));
    feed("\x1b[7`");            CHECK(AT(6, 2));
    feed("\x1b[`");             CHECK(AT(0, 2));
    feed("\x1b[999`");          CHECK(AT(mx, 2));
    feed("\x1b[7`\x1b[12d");    CHECK(AT(6, 11));
    feed("\x1b[d");             CHECK(AT(6, 0));
    feed("\x1b[5d\x1b[0d");     CHECK(AT(6, 0));
    feed("\x1b[999d");          CHECK(AT(6, my));
    feed("\x1b[1;1HQ");         CHECK(cell(0, 0) == 'Q');
}

static void t_hpr_vpr(void) {
    int mx = maxTcurs.x, my = maxTcurs.y;
    feed("\x1b[1;1H\x1b[5a");   CHECK(AT(5, 0));
    feed("\x1b[a");             CHECK(AT(6, 0));
    feed("\x1b[0a");            CHECK(AT(7, 0));
    feed("\x1b[999a");          CHECK(AT(mx, 0));
    feed("\x1b[1;1H\x1b[e");    CHECK(AT(0, 1));
    feed("\x1b[3e");            CHECK(AT(0, 4));
    feed("\x1b[0e");            CHECK(AT(0, 5));
    feed("\x1b[999e");          CHECK(AT(0, my));
    feed("\x1b[1;1HQ");         CHECK(cell(0, 0) == 'Q');
}

// ECH blanks cells (text and pixels) from the cursor, clipped to the row.
static void t_ech(void) {
    setTextSize(1);
    int mx = maxTcurs.x;
    feed("\x1b[0m\x1b[1;1HABCDEFGH");
    feed("\x1b[1;3H\x1b[3X");
    CHECK(AT(2, 0));
    CHECK(cell(1, 0) == 'B' && cell(2, 0) == ' ' && cell(3, 0) == ' ' &&
          cell(4, 0) == ' ' && cell(5, 0) == 'F');
    for (int py = 0; py < FONTHEIGHT; py++)
        for (int bx = 2 * FONTWIDTH / 2; bx < 5 * FONTWIDTH / 2; bx++)
            CHECK(vga_data_array[0][py * SCREENWIDTH / 2 + bx] == 0);
    feed("\x1b[1;7H\x1b[X");    CHECK(cell(6, 0) == ' ' && cell(7, 0) == 'H');
    feed("\x1b[1;8H\x1b[0X");   CHECK(cell(7, 0) == ' ');
    put(mx - 2, 0, 'x'); put(0, 1, 'Z');
    feed("\x1b[1;79H\x1b[99X");
    CHECK(AT(mx - 1, 0));
    CHECK(cell(mx - 2, 0) == 'x' && cell(mx - 1, 0) == ' ' && cell(mx, 0) == ' ');
    CHECK(cell(0, 1) == 'Z');
    feed("\x1b[1;1H\x1b[99999999999X");
    CHECK(cell(0, 1) == 'Z');
    feed("Q");                  CHECK(cell(0, 0) == 'Q');
}

static void t_cht(void) {
    int mx = maxTcurs.x;
    feed("\x1b[1;1H\x1b[I");    CHECK(AT(4, 0));
    feed("\x1b[2I");            CHECK(AT(12, 0));
    feed("\x1b[0I");            CHECK(AT(16, 0));
    feed("\x1b[999I");          CHECK(AT(mx, 0));
    feed("\x1b[1;1H\x1b[99999999999I"); CHECK(AT(mx, 0));
    feed("\x1b[1;1HQ");         CHECK(cell(0, 0) == 'Q');
}

static void t_sgr_inverse_off(void) {
    feed("\x1b[0m\x1b[32;44m\x1b[7m\x1b[27m");
    CHECK(textfgcolor == GREEN_INT && textbgcolor == BLUE_INT);
    feed("\x1b[27m");
    CHECK(textfgcolor == GREEN_INT && textbgcolor == BLUE_INT);
    feed("\x1b[7m\x1b[31m\x1b[27m");
    CHECK(textfgcolor == RED_INT && textbgcolor == BLUE_INT);    feed("\x1b[7m\x1b[Z2;13Z\x1b[Z3;6Z\x1b[27m");
    CHECK(textfgcolor == 13 && textbgcolor == 6);
}

// ?7l: printing in the last column stays there and overwrites the cell.
static void t_decawm(void) {
    int mx = maxTcurs.x, my = maxTcurs.y;
    feed("\x1b[?7l\x1b[1;80HAB");
    CHECK(AT(mx, 0));
    CHECK(cell(mx, 0) == 'B' && cell(0, 1) == ' ');
    put(0, my - 1, 'M');
    feed("\x1b[30;80HXY");
    CHECK(AT(mx, my));
    CHECK(cell(mx, my) == 'Y' && cell(0, my - 1) == 'M');
    feed("\x1b[?7h\x1b[1;80HC");
    CHECK(AT(0, 1));
    CHECK(cell(mx, 0) == 'C');
    feed("Q");                  CHECK(cell(0, 1) == 'Q');
}

// IND keeps the column even with cr2crlf; NEL goes to column 1. Both scroll at the bottom.
static void t_ind_nel(void) {
    int my = maxTcurs.y;
    setCr2Crlf(true);
    feed("\x1b[1;5H\x1b" "D");  CHECK(AT(4, 1));
    feed("Q");                  CHECK(cell(4, 1) == 'Q' && cell(4, 0) == ' ');
    put(0, my, 'M');
    feed("\x1b[30;5H\x1b" "D"); CHECK(AT(4, my));
    CHECK(cell(0, my - 1) == 'M' && cell(0, my) == ' ');
    feed("\x1b[3;5H\x1b" "E");  CHECK(AT(0, 3));
    put(0, my, 'N');
    feed("\x1b[30;5H\x1b" "E"); CHECK(AT(0, my));
    CHECK(cell(0, my - 1) == 'N');
    feed("Q");                  CHECK(cell(0, my) == 'Q');
}

// ESC 7/8 save position, colors, bold and inverse, independently of CSI s/u.
static void t_decsc_decrc(void) {
    feed("\x1b[0m\x1b[1;33;44m\x1b[5;6H\x1b" "7");
    feed("\x1b[0m\x1b[1;1H\x1b" "8");
    CHECK(AT(5, 4));
    CHECK(textfgcolor == LIGHT_YELLOW_INT && textbgcolor == BLUE_INT);
    feed("\x1b[31m");           CHECK(textfgcolor == LIGHT_RED_INT);

    feed("\x1b[0m\x1b[32;44m\x1b[7m\x1b" "7\x1b[0m\x1b" "8");
    CHECK(textfgcolor == BLUE_INT && textbgcolor == GREEN_INT);
    feed("\x1b[27m");
    CHECK(textfgcolor == GREEN_INT && textbgcolor == BLUE_INT);

    feed("\x1b[2;2H\x1b[s\x1b[9;9H\x1b" "7\x1b[1;1H\x1b[u");
    CHECK(AT(1, 1));
    feed("\x1b" "8");           CHECK(AT(8, 8));
    feed("\x1b[1;1HQ");         CHECK(cell(0, 0) == 'Q');
}

// RIS resets the text side only.
static void t_ris(void) {
    enableCurs(true);
    feed("\x1b[1;31;44m\x1b[7m\x1b[?7l\x1b[?25l\x1b[5;5HTEXT");
    feed("\x1b" "c");
    CHECK(AT(0, 0));
    CHECK(textfgcolor == WHITE_INT && textbgcolor == BLACK_INT);
    CHECK(cursorEnabled);
    CHECK(cell(4, 4) == ' ' && cell(0, 0) == ' ');
    feed("\x1b[32m");           CHECK(textfgcolor == GREEN_INT);
    feed("\x1b[7m");            CHECK(textfgcolor == BLACK_INT && textbgcolor == GREEN_INT);
    feed("\x1b[0m\x1b[1;80HC"); CHECK(AT(0, 1));
    feed("Q");                  CHECK(cell(0, 1) == 'Q');
}

// Other bytes after ESC are still printed.
static void t_esc_other(void) {
    feed("\x1b[1;1H\x1b" "1");  CHECK(cell(0, 0) == '1');
}

static const struct { const char *name; void (*fn)(void); } cases[] = {
    { "move_oversized",           t_move_oversized },
    { "hvp_cha_hpa_vpa",          t_hvp_cha_hpa_vpa },
    { "hpr_vpr",                  t_hpr_vpr },
    { "ech",                      t_ech },
    { "cht",                      t_cht },
    { "sgr_inverse_off",          t_sgr_inverse_off },
    { "decawm",                   t_decawm },
    { "ind_nel",                  t_ind_nel },
    { "decsc_decrc",              t_decsc_decrc },
    { "ris",                      t_ris },
    { "esc_other",                t_esc_other },
    { "sgr_palette",              t_sgr_palette },
    { "sgr_bright_glyph",         t_sgr_bright_glyph },
    { "sgr_inverse",              t_sgr_inverse },
    { "sgr_truecolor_skipped",    t_sgr_truecolor_skipped },
    { "cursor_visibility",        t_cursor_visibility },
    { "parameterless_terminator", t_parameterless_terminator },
    { "parameterised_forms",      t_parameterised_forms },
    { "param_saturation",         t_param_saturation },
    { "vram_set",                 t_vram_set },
    { "vram_copy",                t_vram_copy },
    { "fillrect_clip",            t_fillrect_clip },
    { "sprite_height",            t_sprite_height },
    { "tile_height",              t_tile_height },
    { "load_wrap",                t_load_wrap },
};

int main(int argc, char **argv) {
    unsigned n = sizeof cases / sizeof *cases;
    if (argc < 2) return 2;
    if (!strcmp(argv[1], "list")) {
        for (unsigned i = 0; i < n; i++) puts(cases[i].name);
        return 0;
    }
    for (unsigned i = 0; i < n; i++) {
        if (!strcmp(argv[1], cases[i].name)) {
            alarm(60);      // a loader waiting for bytes that never come is a FAIL
            initVGA();
            cases[i].fn();
            return fails ? 1 : 0;
        }
    }
    fprintf(stderr, "unknown case %s\n", argv[1]);
    return 2;
}
