/**
 * MIT License
 * Copyright (c) 2021-2024 Jim Jagielski
 */
// escape sequence state
enum escape_state{ESC_READY, MAYBE_ESC_SEQ, ESC_COLLECT};

#define MAX_ESC_PARAMS 6
enum escape_state esc_state = ESC_READY;
static int escP[MAX_ESC_PARAMS];
static bool parameter_q;
static bool hex_entry;
static bool ext_intro;      // the 'Z'/'z' that introduces an extended command has been seen
static int esc_parameter_count = 0;

// Parameters saturate here: later arithmetic (e.g. y * SCREENWIDTH) must not overflow an int.
#define ESC_PARAM_MAX 0xFFFFF
static unsigned char esc_c1;
static unsigned char esc_final_byte;

// Clear escape sequence parameters
static void clear_escape_parameters(void) {
    for (int i = 0; i < MAX_ESC_PARAMS; i++) {
        escP[i] = 0;
    }
    esc_parameter_count = 0;
    ext_intro = false;
}

// Reset escape sequence processing
static void reset_escape_sequence(void) {
    clear_escape_parameters();
    esc_state = ESC_READY;
    esc_c1 = 0;
    esc_final_byte = 0;
    parameter_q = false;
    hex_entry = false;
}

static bool text_bold, text_inverse;
// Applied by handleByte() on exit, which otherwise restores the cursor state it found.
static int curs_request = -1;

// Under inverse the colors are stored swapped, so a new foreground goes to textbgcolor.
static void sgr_fg(int c) { if (text_inverse) textbgcolor = c; else textfgcolor = c; }
static void sgr_bg(int c) { if (text_inverse) textfgcolor = c; else textbgcolor = c; }

static void sgr_reset(void) {
    textfgcolor = WHITE_INT;
    textbgcolor = BLACK_INT;
    text_bold = false;
    text_inverse = false;
}

// tcurs is signed char, so clamp in int before storing.
static void moveTxtCursor(int x, int y) {
    if (x < 0) x = 0; else if (x > maxTcurs.x) x = maxTcurs.x;
    if (y < 0) y = 0; else if (y > maxTcurs.y) y = maxTcurs.y;
    tcurs.x = x;
    tcurs.y = y;
}

// DECSC/DECRC slot; restoring before any save gives home and default colors.
static struct {
    int x, y;
    char fg, bg;
    bool bold, inverse;
} decsc = {0, 0, WHITE_INT, BLACK_INT, false, false};

static void eraseCells(int row, int col_start, int col_end) {
    int ncols = col_end - col_start + 1;
    int idx = col_start + row * textrow_size;
    dma_memset(terminal + idx, ' ', ncols, true);
    drawFilledRect(col_start * FONTWIDTH, row * FONTHEIGHT, ncols * FONTWIDTH, FONTHEIGHT, textbgcolor, false);
}

// Byte offset of pixel (x,y) in a framebuffer, or -1 if it is off-screen.
static int vram_offset(int x, int y) {
    if (x < 0 || x >= SCREENWIDTH || y < 0 || y >= SCREENHEIGHT)
        return -1;
    return (y * SCREENWIDTH + x) >> 1;
}

static void esc_sequence_received(void) {
    int n,m;
    int start,end;

    if (esc_c1 == '[') {
        // CSI
        switch(esc_final_byte){
            case 'A':
            // Cursor Up
            //Moves the cursor n (default 1) cells
                n = escP[0];
                if (n == 0) {
                    n = 1;
                }
                moveTxtCursor(tcurs.x, tcurs.y - n);
                break;
            case 'B':
            case 'e': // VPR
            // Cursor Down
            //Moves the cursor n (default 1) cells
                n = escP[0];
                if (n == 0) {
                    n = 1;
                }
                moveTxtCursor(tcurs.x, tcurs.y + n);
                break;
            case 'C':
            case 'a': // HPR
            // Cursor Forward
            //Moves the cursor n (default 1) cells
                n = escP[0];
                if (n == 0) {
                    n = 1;
                }
                moveTxtCursor(tcurs.x + n, tcurs.y);
                break;
            case 'D':
            // Cursor Backward
            //Moves the cursor n (default 1) cells
                n = escP[0];
                if (n == 0) {
                    n = 1;
                }
                moveTxtCursor(tcurs.x - n, tcurs.y);
                break;
            case 'E':
            // Cursor Next Line - move down n lines, to column 0
                n = escP[0];
                if (n == 0) {
                    n = 1;
                }
                moveTxtCursor(0, tcurs.y + n);
                break;
            case 'F':
            // Cursor Previous Line - move up n lines, to column 0
                n = escP[0];
                if (n == 0) {
                    n = 1;
                }
                moveTxtCursor(0, tcurs.y - n);
                break;
            case 'H':
            case 'f': // HVP
            // Moves the cursor to row n, column m
            // The parameters are 1-based, and default to 1
            // Recall internally our text cursors are zero based
                n = escP[0] ? escP[0] : 1;
                m = escP[1] ? escP[1] : 1;
                moveTxtCursor(m - 1, n - 1);
                break;
            case 'G': // CHA
            case '`': // HPA
                n = escP[0] ? escP[0] : 1;
                moveTxtCursor(n - 1, tcurs.y);
                break;
            case 'd': // VPA
                n = escP[0] ? escP[0] : 1;
                moveTxtCursor(tcurs.x, n - 1);
                break;
            case 'I': // CHT
                n = escP[0] ? escP[0] : 1;
                moveTxtCursor(tcurs.x + n * tabspace, tcurs.y);
                break;
            case 'X': // ECH: erase n cells from the cursor, which does not move
                n = escP[0] ? escP[0] : 1;
                end = tcurs.x + n - 1;
                eraseCells(tcurs.y, tcurs.x, end > maxTcurs.x ? maxTcurs.x : end);
                break;
            case 'K':
            // Erases part of the line.
            // Cursor position does not change.
                switch(escP[0]){
                    case 0:
                        eraseCells(tcurs.y, tcurs.x, maxTcurs.x);
                        break;
                    case 1:
                        eraseCells(tcurs.y, 0, tcurs.x);
                        break;
                    case 2:
                        eraseCells(tcurs.y, 0, maxTcurs.x);
                        break;
                }
                break;
            case 'J':
                switch(escP[0]){
                    case 0:
                        // clear from cursor to end of screen
                        eraseCells(tcurs.y, tcurs.x, maxTcurs.x);
                        for (int row = tcurs.y + 1; row <= maxTcurs.y; row++) {
                            eraseCells(row, 0, maxTcurs.x);
                        }
                        break;
                    case 1:
                        // clear from cursor to beginning of the screen
                        for (int row = 0; row < tcurs.y; row++) {
                            eraseCells(row, 0, maxTcurs.x);
                        }
                        eraseCells(tcurs.y, 0, tcurs.x);
                        break;
                    case 2:
                    case 3:
                        // clear entire screen
                        clearScreen();
                        setTxtCursor(0,0);
                        break;
                }
                break;
            case 'S':
            // Scroll whole page up by n (default 1) lines. New lines are added at the bottom.
                n = escP[0];
                if (n == 0) {
                    n = 1;
                }
                if (n >= (maxTcurs.y + 1)) {
                    clearScreen();
                } else {
                    termScrollUp(n);
                }
                break;
            case 'h': // SM - Set Mode
                if (parameter_q && (escP[0] == 25)) {
                    curs_request = 1;
                }
                if (parameter_q && (escP[0] == 7)) {
                    autowrap = true;
                }
                if (parameter_q && (escP[0] == 4)) {
                    // show cursor
                    enableSmoothScroll(true);
                }
                break;
            case 'l': // RM - Reset Mode
                if (parameter_q && (escP[0] == 25)) {
                    curs_request = 0;
                }
                if (parameter_q && (escP[0] == 7)) {
                    autowrap = false;
                }
                if (parameter_q && (escP[0] == 4)) {
                    // show cursor
                    enableSmoothScroll(false);
                }
                break;
            case 'm': // SGR - Select Graphic Rendition
                for (int i = 0; i <= esc_parameter_count && i < MAX_ESC_PARAMS; i++) {
                    n = escP[i];
                    if (n == 0) {
                        sgr_reset();
                    } else if (n == 1) {
                        text_bold = true;
                    } else if (n == 7) {
                        if (!text_inverse) {
                            swap(textfgcolor, textbgcolor);
                            text_inverse = true;
                        }
                    } else if (n == 22) {
                        text_bold = false;
                    } else if (n == 27) {
                        if (text_inverse) {
                            swap(textfgcolor, textbgcolor);
                            text_inverse = false;
                        }
                    } else if ((n >= 30) && (n <= 37)) {
                        sgr_fg(ansi_pallet[n-30] + (text_bold ? 8 : 0));
                    } else if ((n == 38 || n == 48) && (i+1 < MAX_ESC_PARAMS) && (i+1 <= esc_parameter_count)) {
                        if ((escP[i+1] == 5) && (i+2 < MAX_ESC_PARAMS) && (i+2 <= esc_parameter_count)) {
                            if (n == 38) sgr_fg(escP[i+2] & 0x0f);
                            else sgr_bg(escP[i+2] & 0x0f);
                            i += 2;
                        } else if (escP[i+1] == 2) {
                            i += 4;     // 24-bit color is not supported; skip r;g;b
                        }
                    } else if (n == 39) {
                        sgr_fg(WHITE_INT);
                    } else if ((n >= 40) && (n <= 47)) {
                        sgr_bg(ansi_pallet[n-40]);
                    } else if (n == 49) {
                        sgr_bg(BLACK_INT);
                    } else if ((n >= 90) && (n <= 97)) {
                        sgr_fg(ansi_pallet[n-90] + 8);
                    } else if ((n >= 100) && (n <= 107)) {
                        sgr_bg(ansi_pallet[n-100] + 8);
                    }
                }
                break;
            case 'u':
            // move to saved cursor position
                tcurs.x = savedTcurs.x;
                tcurs.y = savedTcurs.y;
                break;
            case 's':
            // save cursor position
                savedTcurs.x = tcurs.x;
                savedTcurs.y = tcurs.y;
                break;
            case 'Z':  // Extended commands
                switch (escP[0]) {
                    // --- Utility (0-11) ---
                    case 0: // Write a raw character: Esc[Z0;<char>Z
                        writeChar(escP[1]);
                        break;
                    case 1: // Sound: Esc[Z1;<val>Z
                        multicore_fifo_push_blocking((uint32_t)escP[1]);
                        break;
                    case 2: // Set fg color: Esc[Z2;<color>Z
                        sgr_fg(escP[1] & 0x0f);
                        break;
                    case 3: // Set bg color: Esc[Z3;<color>Z
                        sgr_bg(escP[1] & 0x0f);
                        break;
                    case 4: // VRAM copy: Esc[Z4;<x1>;<y1>;<x2>;<y2>;<len>Z
                        start = vram_offset(escP[1], escP[2]);
                        end = vram_offset(escP[3], escP[4]);
                        if (start >= 0 && end >= 0) {
                            n = escP[5] >> 1;
                            if (n > txcount - start) n = txcount - start;
                            if (n > txcount - end) n = txcount - end;
                            if (n > 0)
                                dma_memcpy(&vga_data_array[db_draw][end], &vga_data_array[db_draw][start], n, true);
                        }
                        break;
                    case 5: // VRAM set: Esc[Z5;<x>;<y>;<byte>;<len>Z
                        start = vram_offset(escP[1], escP[2]);
                        if (start >= 0) {
                            n = escP[4] >> 1;
                            if (n > txcount - start) n = txcount - start;
                            if (n > 0)
                                dma_memset(&vga_data_array[db_draw][start], escP[3], n, true);
                        }
                        break;
                    case 6: // VGA scroll up: Esc[Z6;<lines>Z
                        vgaScrollUp(escP[1]);
                        break;
                    case 7: // VGA scroll left: Esc[Z7;<pixels>Z
                        vgaScrollLeft(escP[1]);
                        break;
                    case 8: // Copy show to draw buffer: Esc[Z8Z
                        show2drawDB();
                        break;
                    case 9: // Switch double buffer: Esc[Z9Z
                        switchDB();
                        break;
                    case 10: // Enable double buffering: Esc[Z10;<mode>Z
                             // mode 1 = pointer-swap, 0/absent = copy (default)
                        setDBSwap(escP[1] == 1);
                        enableDB();
                        break;
                    case 11: // Disable double buffering: Esc[Z11Z
                        disableDB();
                        break;
                    // --- Sprites and Tiles (12-19) ---
                    // Coordinates are biased by 1000 (send x+1000, y+1000)
                    // to allow negative positions for off-screen clipping.
                    case 12: // Load sprite: Esc[Z12;<sn>;<width>;<height>Z + raw bytes
                        loadSprite(escP[1], escP[2], escP[3], NULL);
                        break;
                    case 13: // Draw sprite: Esc[Z13;<sn>;<x+1000>;<y+1000>;<erase>Z
                        drawSprite(escP[1], escP[2] - 1000, escP[3] - 1000, escP[4] != 0);
                        break;
                    case 14: // Erase sprite: Esc[Z14;<sn>Z
                        eraseSprite(escP[1]);
                        break;
                    case 15: // Move sprite: Esc[Z15;<sn>;<x+1000>;<y+1000>Z
                        moveSprite(escP[1], escP[2] - 1000, escP[3] - 1000);
                        break;
                    case 16: // Hide sprite: Esc[Z16;<sn>Z
                        hideSprite(escP[1]);
                        break;
                    case 17: // Refresh all sprites: Esc[Z17Z
                        refreshSprites();
                        break;
                    case 18: // Load tile: Esc[Z18;<sn>;<width>;<height>Z + raw bytes
                        loadTile(escP[1], escP[2], escP[3], NULL);
                        break;
                    case 19: // Draw tile: Esc[Z19;<sn>;<x+1000>;<y+1000>Z
                        drawTile(escP[1], escP[2] - 1000, escP[3] - 1000);
                        break;
                    // --- Graphics primitives (20-28) ---
                    case 20: // Draw pixel: Esc[Z20;<x>;<y>Z
                        drawPixel(escP[1], escP[2], textfgcolor, false);
                        break;
                    case 21: // Draw character: Esc[Z21;<x>;<y>;<char>Z
                        drawChar(escP[1], escP[2], escP[3], textfgcolor, textbgcolor, 1, false);
                        break;
                    case 22: // Draw line: Esc[Z22;<x1>;<y1>;<x2>;<y2>[;<color>]Z
                        drawLine(escP[1], escP[2], escP[3], escP[4],
                            esc_parameter_count > 4 ? escP[5] & 0x0f : textfgcolor, false);
                        break;
                    case 23: // Draw rect: Esc[Z23;<x>;<y>;<w>;<h>[;<color>]Z
                        drawRect(escP[1], escP[2], escP[3], escP[4],
                            esc_parameter_count > 4 ? escP[5] & 0x0f : textfgcolor, false);
                        break;
                    case 24: // Draw filled rect: Esc[Z24;<x>;<y>;<w>;<h>[;<color>]Z
                        drawFilledRect(escP[1], escP[2], escP[3], escP[4],
                            esc_parameter_count > 4 ? escP[5] & 0x0f : textfgcolor, false);
                        break;
                    case 25: // Draw circle: Esc[Z25;<x>;<y>;<r>[;<color>]Z
                        drawCircle(escP[1], escP[2], escP[3],
                            esc_parameter_count > 3 ? escP[4] & 0x0f : textfgcolor, false);
                        break;
                    case 26: // Draw filled circle: Esc[Z26;<x>;<y>;<r>[;<color>]Z
                        drawFilledCircle(escP[1], escP[2], escP[3],
                            esc_parameter_count > 3 ? escP[4] & 0x0f : textfgcolor, false);
                        break;
                    case 27: // Draw rounded rect: Esc[Z27;<x>;<y>;<w>;<h>;<r>Z
                        drawRoundRect(escP[1], escP[2], escP[3], escP[4], escP[5], textfgcolor, false);
                        break;
                    case 28: // Draw filled rounded rect: Esc[Z28;<x>;<y>;<w>;<h>;<r>Z
                        drawFilledRoundRect(escP[1], escP[2], escP[3], escP[4], escP[5], textfgcolor, false);
                        break;
                }
                break;
            default:
                break;
        }
    }
    else {
        ; // ignore everything else
    }
    // our work here is done
    reset_escape_sequence();
}

// ESC followed by a single final byte. Returns false if chrx is not one we handle.
static bool esc_single(unsigned char chrx) {
    switch (chrx) {
        case 'D': // IND
            lineFeed();
            break;
        case 'E': // NEL
            tcurs.x = 0;
            lineFeed();
            break;
        case '7': // DECSC
            decsc.x = tcurs.x;
            decsc.y = tcurs.y;
            decsc.fg = textfgcolor;
            decsc.bg = textbgcolor;
            decsc.bold = text_bold;
            decsc.inverse = text_inverse;
            break;
        case '8': // DECRC
            moveTxtCursor(decsc.x, decsc.y);
            textfgcolor = decsc.fg;
            textbgcolor = decsc.bg;
            text_bold = decsc.bold;
            text_inverse = decsc.inverse;
            break;
        case 'c': // RIS, text side only
            sgr_reset();
            autowrap = true;
            clearScreen();
            moveTxtCursor(0, 0);
            curs_request = 1;
            break;
        default:
            return false;
    }
    return true;
}

// Collect escape sequence info
static bool collect_sequence(unsigned char chrx) {
    // waiting on parameter character, semicolon or final byte
    if (chrx=='Z' && !ext_intro && esc_parameter_count==0) {
        ext_intro = true;  // introducer; a later 'Z' is the final byte even with no parameters
    } else if (chrx=='z' && esc_parameter_count==0) {
        hex_entry = true;
        ext_intro = true;
    } else if (hex_entry && isxdigit(chrx)) {
        // esc_parameter_count can legally equal MAX_ESC_PARAMS after a
        // trailing ';' — ignore further digits (as the decimal path does)
        if (esc_parameter_count < MAX_ESC_PARAMS) {
            int d = isdigit(chrx) ? chrx - '0' : toupper(chrx) - 'A' + 10;
            int *p = &escP[esc_parameter_count];
            *p = (*p > (ESC_PARAM_MAX - d) / 16) ? ESC_PARAM_MAX : *p * 16 + d;
        }
    } else if (isdigit(chrx)) {
        // parameter value
        if(esc_parameter_count < MAX_ESC_PARAMS) {
            int d = chrx - '0';
            int *p = &escP[esc_parameter_count];
            *p = (*p > (ESC_PARAM_MAX - d) / 10) ? ESC_PARAM_MAX : *p * 10 + d;
        }
    } else if (chrx == ';') {
        // move to next param
        if (esc_parameter_count < MAX_ESC_PARAMS) {
            esc_parameter_count++;
        }
    } else if (chrx == '?') {
        parameter_q=true;
    } else if ((chrx >= '@') && (chrx < '~')) {
        // final byte, register and handle
        esc_final_byte = chrx;
        esc_sequence_received();
    } else {
        // Huh? Makes no sense. Punt and print
        return false;
    }
    return true;
}
