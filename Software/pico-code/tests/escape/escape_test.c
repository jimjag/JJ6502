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
extern volatile char textfgcolor;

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

static const struct { const char *name; void (*fn)(void); } cases[] = {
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
