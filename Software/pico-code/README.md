
# JJ6502: The RP2040/RP2350 Console Chip

`pico_core` serves as the core code for the rp2040/rp2350 Pi Pico support chip for the JJ6502 SBC. It performs 4 main functions:

* Interfaces with a PS/2 keyboard for console input
* Outputs VGA at 640x480, 4-bit color
* Provides Smart Terminal, Graphics and Text mode primitives
* Sound generation and output (4 voices, 10 tones)

## PS/2 Keyboard

2 __GPIO__ pins are used on the Pi Pico for the PS/2 data and clock signals. Data is
read and serialized using a __PIO__ state machine. This data is then fed into the
VGA/terminal subsystem (if desired) as well as sent to the JJ6502 system using 7 pins on
the VIA chip and one pin for the data handshake. In general, we expect the 6502 to echo back
any characters rec'd/sent from the PS/2 system.

PS/2 scancodes are translated to ASCII, and support uppercase, lowercase and
control characters. The __arrow keys__ are specially handled and mapped
to ASCII `0x11` through `0x14`.

## VGA Output

The Pi Pico supports a resolution of 640x480 pixels at 60Hz, with a 4 bit
color palette. The `HSYNC`, `VSYNC` and `RGBI` signals are generated using
3 __PIO__ state machines with 6 output pins. Higher resolutions are possible
but are limited by the onboard memory available on the __RP2040__.

The display itself is fully bitmapped, allowing for each individual pixel
to be directly addressed via pseudo VRAM.  Changes to the bitmap are automatically reflected
in the output using the __Pico__ DMA capability. Internally, each pixel is stored in 4bits of 1/2 of byte (ie: 2 pixels per byte), substantially reducing the memory footprint of the bitmapped display. Double buffering can be used to minimize flickering if using the Pi Pico2 (RP2350). See below for more details.

Character bytes can be written to the __Pico__ from the 65C02 by simply writing
to the Pico's mapped direct address. This uses 8 pins on the Pico for the
data and 1 pin to serve as a `write/data-ready/chip-select` signal.

## Terminal: Graphics and Text

Included in the VGA subsystem is a set of text and graphics primitives. Note that these are only guaranteed to work on the VGA console (although the generic escape sequences should work via the serial connection to any vt100 compliant emulator). These include:

### Graphics

* Drawing a pixel
* Drawing a line
* Drawing an outlined rectangle
* Drawing a filled rectangle
* Drawing a circle
* Drawing a filled circle

### Terminal/Text

* 80x30 screen size (8x16 fonts)
* Multiple font glyphs
* * Sweet 16 font ([preview](./font_previews/sweet16-preview-8x16.png)) | Font #0
* * ACM font ([preview](./font_previews/acm-preview-8x16.png)) | Font #1
* * Toshiba font ([preview](./font_previews/toshiba-preview-8x16.png)) | Font #2
* * Sperry font ([preview](./font_previews/sperry-preview-8x16.png)) | Font #3
* * Verite font ([preview](./font_previews/verite-preview-8x16.png)) | Font #4
* Fully addressable cursor
* Blinking cursor
* Smooth and Jump scrolling
* A subset of ANSI/Xterm/VT100 escape sequences

### Supported Escape Sequences

#### Standard

* `ESC[<n>A` Move text cursor up `<n>` lines (Arrow Up)
* `ESC[<n>B` Move text cursor down `<n>` lines (Arrow Down)
* `ESC[<n>C` Move text cursor right `<n>` cells (Arrow Right)
* `ESC[<n>D` Move text cursor left `<n>` cells (Arrow Left)
* `ESC[<n>E` Move text cursor down `<n>` lines, to column 1
* `ESC[<n>F` Move text cursor up `<n>` lines, to column 1
* `ESC[H` Move text cursor to home `(1,1)`
* `ESC[<row>;<col>H` Move text cursor to row `<row>`, column `<col>`
* `ESC[<row>;<col>f` Same as `ESC[<row>;<col>H`
* `ESC[<n>G` or ``ESC[<n>` `` Move text cursor to column `<n>`
* `ESC[<n>d` Move text cursor to row `<n>`
* `ESC[<n>a` Move text cursor right `<n>` cells (same as `ESC[<n>C`)
* `ESC[<n>e` Move text cursor down `<n>` lines (same as `ESC[<n>B`)
* `ESC[<n>I` Move text cursor right `<n>` tabs of 4 cells
* `ESC[<n>X` Erase `<n>` cells from the text cursor, stopping at the end of the line. The cursor does not move
* `ESC[0J` or `ESC[J` Clear from the text cursor to the end of the screen
* `ESC[1J` Clear from the start of the screen to the text cursor
* `ESC[2J` or `ESC[3J` Clear entire screen and home the text cursor
* `ESC[0K` or `ESC[K` Clear from the text cursor to the end of the line
* `ESC[1K` Clear from the start of the line to the text cursor
* `ESC[2K` Clear the entire line. The `K` forms do not move the cursor
* `ESC[<n>S` Scroll up `<n>` lines
* `ESC[?4h` Enable smooth scrolling
* `ESC[?25h` Enable/show cursor
* `ESC[?4l` Disable smooth scrolling - use jump scrolling
* `ESC[?25l` Disable/hide cursor
* `ESC[?7h` Enable auto-wrap at the end of a line (the default)
* `ESC[?7l` Disable auto-wrap: characters printed in the last column overwrite it
* `ESC[0m` Reset to default foreground (FG) and background (BG) colors
* `ESC[1m` Bold: `ESC[<30–37>m` colors selected after it use their bright versions
* `ESC[22m` Bold off. A color already brightened stays bright
* `ESC[7m` Reverse colors (swap FG and BG); repeating it has no further effect
* `ESC[27m` Turn reverse colors off
* `ESC[<30–37>m` Set FG color to `<30-37>`(ANSI color; 37 is light grey)
* `ESC[38;5;<n>m` Set FG color to palette index `<n>` (0–15, see the color table below)
* `ESC[<40–47>m` Set BG color to `<40-47>`(ANSI color; 47 is light grey)
* `ESC[48;5;<n>m` Set BG color to palette index `<n>` (0–15, see the color table below)
* `ESC[39m` Set FG color to the default (white)
* `ESC[49m` Set BG color to the default (black)
* `ESC[<90–97>m` Set FG color to the bright version of ANSI color `<90-97>` (97 is white)
* `ESC[<100–107>m` Set BG color to the bright version of ANSI color `<100-107>` (107 is white)
* `ESC[s` Save text cursor position
* `ESC[u` Move text cursor to saved position
* `ESC D` Move text cursor down one line, scrolling at the bottom
* `ESC E` Move text cursor to the start of the next line, scrolling at the bottom
* `ESC 7` Save text cursor position, colors, bold and reverse (separate from `ESC[s`)
* `ESC 8` Restore what `ESC 7` saved
* `ESC c` Reset: default colors and attributes, auto-wrap on, clear the screen, home and show the cursor. Sprites, Tiles, double buffering and sound are left alone

NOTE: Text cursor positions are 1-based: (1,1) to (80,30) in keeping with ANSI terminal standards.

#### Extensions

Extended commands have the form `ESC[Z<cmd>;<arg>;...Z`. Arguments are decimal and saturate at 1048575; a lowercase `z` in place of the leading `Z` (eg: `ESC[za;Z` for command 10) makes the arguments hex. Wherever a `<color>` is taken it is a palette index from 0 to 15 (see the color table below), not an RGB332 value.

* `ESC[Z0;<c>Z` (or `ESC[Z;<c>Z`) Write character `<c>` at current text cursor position
* `ESC[Z1;<code>Z` Send ascii char decimal code`<code>` to the rp2040 Sound `soundTask()` function (see `pico_synth_ex.c`). For example, `ESC[Z1;101Z` will send `e` to `soundTask()` to play a single `Mi` note
* `ESC[Z2;<color>Z` Set FG color to `<color>`
* `ESC[Z3;<color>Z` Set BG color to `<color>`
* `ESC[Z4;<x1>;<y1>;<x2>;<y2>;<size>Z` VRAM copy `<size>` pixels from `(x1,y1)` to `(x2,y2)`. A start or destination point off the screen makes the command a no-op, and `<size>` is clipped to the end of VRAM. Overlapping regions are only copied correctly when the destination comes before the source (as when scrolling)
* `ESC[Z5;<x>;<y>;<val>;<len>Z` VRAM set `<len>` pixels from `(x,y)` to the byte `<val>` (two pixels). A start point off the screen makes the command a no-op, and `<len>` is clipped to the end of VRAM
* `ESC[Z6;<lines>Z` Scroll VGA screen up `<lines>` pixel rows (0 scrolls one text row, 16 pixel rows)
* `ESC[Z7;<pixels>Z` Scroll VGA screen left `<pixels>` pixels
* `ESC[Z8Z` Copy VGA Display buffer to the Drawing buffer.
* `ESC[Z9Z` Flag VGA system to switch VGA Display and Drawing buffers at next frame.
* `ESC[Z10Z` Enable VGA double buffering in copy mode. `ESC[Z10;1Z` enables it in pointer-swap mode (see Double Buffering below).
* `ESC[Z11Z` Disable VGA double buffering.

##### Sprites and Tiles
Sprites and Tiles are described in more detail below. Their X and Y coordinates are sent with 1000 added (`x+1000`, `y+1000`) so that negative, partly off-screen positions can be expressed. There are 32 Sprite slots and 32 Tile slots (`<sn>` is 0–31).

* `ESC[Z12;<sn>;<width>;<height>Z` Load Sprite `<sn>`. The `Z` is followed by `<width>*<height>` raw RGB332 bytes, row by row. `<width>` is 16 or 32 (anything else is treated as 16) and `<height>` is 1 to 255. A load with a height over 255 is rejected, but its pixel bytes are still consumed. If `<sn>` is out of range the pixel bytes are not consumed, so don't send them. Loading into an occupied slot replaces the Sprite
* `ESC[Z13;<sn>;<x+1000>;<y+1000>;<erase>Z` Draw Sprite `<sn>`. If `<erase>` is non-zero, or the new position overlaps the current one, the Sprite's saved background is restored first. Otherwise the old image stays on screen; use `ESC[Z15` to move a Sprite
* `ESC[Z14;<sn>Z` Erase Sprite `<sn>` from the screen
* `ESC[Z15;<sn>;<x+1000>;<y+1000>Z` Move Sprite `<sn>`: erase it, redraw it at the new position and repair any overlapping Sprites
* `ESC[Z16;<sn>Z` Hide Sprite `<sn>`; it keeps its layer, so drawing it again puts it back at the same level
* `ESC[Z17Z` Refresh (erase and redraw) all visible Sprites in layer order
* `ESC[Z18;<sn>;<width>;<height>Z` Load Tile `<sn>`; same payload rules as `ESC[Z12`. A Tile slot can't be reloaded: loading into an occupied slot is ignored and its pixel bytes are not consumed
* `ESC[Z19;<sn>;<x+1000>;<y+1000>Z` Draw Tile `<sn>`

##### Graphics Primitives
An optional trailing `<color>` is used for that one primitive instead of the current FG color, which is left unchanged. The rounded rectangles always use the FG color.

* `ESC[Z20;<x>;<y>Z` Draw pixel at `(x,y)` with current FG color
* `ESC[Z21;<x>;<y>;<c>Z` Draw character `<c>` at `(x,y)` with current FG color on the current BG color
* `ESC[Z22;<x0>;<y0>;<x1>;<y1>[;<color>]Z` Draw line from `(x0,y0)` to `(x1,y1)`
* `ESC[Z23;<x>;<y>;<w>;<h>[;<color>]Z` Draw rectangle starting at `(x,y)` with width `w` (x-axis) and height `h` (y-axis)
* `ESC[Z24;<x>;<y>;<w>;<h>[;<color>]Z` Draw filled rectangle starting at `(x,y)` with width `w` (x-axis) and height `h` (y-axis)
* `ESC[Z25;<x>;<y>;<r>[;<color>]Z` Draw circle with center at `(x,y)` radius `r`
* `ESC[Z26;<x>;<y>;<r>[;<color>]Z` Draw filled circle with center at `(x,y)` radius `r`
* `ESC[Z27;<x>;<y>;<w>;<h>;<r>Z` Draw rounded rectangle starting at `(x,y)` with width `w` (x-axis) and height `h` (y-axis) and corner radius of `<r>`
* `ESC[Z28;<x>;<y>;<w>;<h>;<r>Z` Draw filled rounded rectangle starting at `(x,y)` with width `w` (x-axis) and height `h` (y-axis) and corner radius of `<r>`

VRAM pixel locations are 0-based: (0,0) to (639, 479).
NOTE: The VGA system uses 2 pixels per byte of screen memory, so keep this in mind for VRAM copy/set operations.

Graphics (lines, circles, ...) use the current FG color unless a `<color>` is given.

Our color set uses:
```
RGB:         RGB332:      Us:
--------      ----      ------------
0x000000  ->  0x00  ->  Black
0xc00000  ->  0xc0  ->  Red
0x00c000  ->  0x18  ->  Green
0xc0c000  ->  0xd8  ->  Yellow
0x0000c0  ->  0x03  ->  Blue
0xc000c0  ->  0xc3  ->  Magenta
0x00c0c0  ->  0x1b  ->  Cyan
0xc0c0c0  ->  0xdb  ->  Light Grey
0x808080  ->  0x92  ->  Grey
0xff0000  ->  0xe0  ->  Bright Red
0x00ff00  ->  0x1c  ->  Bright Green
0xffff00  ->  0xfc  ->  Bright Yellow
0x0080ff  ->  0x13  ->  Bright Blue
0xff00ff  ->  0xe3  ->  Bright Magenta
0x00ffff  ->  0x1f  ->  Bright Cyan
0xffffff  ->  0xff  ->  White

0xffc0cb/*  ->  0xfb  ->  Transparent  // All other colors are assumed to be transparent

enum colors { BLACK=0x00, RED=0xc0; GREEN=0x18, YELLOW=0xd8,
    BLUE=0x03, MAGENTA=0xc3, CYAN=0x1b, LIGHT_GREY=0xdb,
    GREY=0x92, LIGHT_RED=0xe0, LIGHT_GREEN=0x1c, LIGHT_YELLOW=0xfc,
    LIGHT_BLUE=0x13, LIGHT_MAGENTA=0xe3, LIGHT_CYAN=0x1f, WHITE=0xff,
    TRANSPARENT=0xfb };

```

When creating graphics, including Sprites and Tiles, use the above RGB colors
for the master copies and then use software such as
`./lv_img_conv.js -c CF_TRUE_COLOR -f` to create an RGB332 bitmap from
the RGB image itself (see https://github.com/lvgl/lv_img_conv). You can also create the bimap directly, using the
RGB332 values as well. When Sprites and Tiles are loaded, the RGB332 colors,
including transparency, are converted to our internal colors. Escape sequences
that take a color (eg: `ESC[Z2;<color>Z`) use the internal color number instead:
the 0–15 position in the table above, from Black (0) to White (15).

## Sprites and Tiles
We support 2 sizes for Sprites and Tiles: 16pixel widths and 32pixel widths. Heights are variable, from 1 to 255 rows. There are 32 Sprite slots and 32 Tile slots. The difference between the 2 is that Sprites can be moved around the screen, whereas Tiles are assumed to be fixed in place. Their creation is the exact same process, so I will use the term Sprite for both.

### Overview
Basically, one designs a Sprite in a graphics editor (such as GIMP or Aseprite) and exports it as a bitmap (*.bmp) file. Be sure to use the color values noted above for the RGB332 values. Then `lv_img_conv.js` is used to create the C array of RGB332 values for the Sprite (look for the `#if LV_COLOR_DEPTH == 1 || LV_COLOR_DEPTH == 8` section in the generated *.c file).

To use the Sprite, one must first load it into the VGA subsystem using the `loadSprite()` function. This will allocate memory for the Sprite and copy the RGB332 values into it. It will also create additional memory for use when the Sprite is moved around the screen. The Sprite can then be drawn to the screen using the `drawSprite()` function.

### Background and Transparency
Due to the way the VGA subsystem works, and especially the fact that all graphics are drawn to a single bitmapped display, Sprites need to have the concept of a "transparent" pixel. This is achieved by using a special color value which is reserved for transparency. This color value is `0xfb` and is used to indicate that the pixel should be transparent. Tiles are opaque and have no transparency: a transparent pixel in a Tile is drawn white.

When a Sprite is drawn to the screen, the VGA subsystem will first place a copy of the background that will be covered up by the Sprite into temporary storage. Then, using a combination of XOR and masking, the Sprite is drawn to the display. To move a Sprite, use `moveSprite()` (`ESC[Z15`): it restores the original background, draws the Sprite at the new location and repairs any overlapping Sprites. This prevents having to redraw the entire screen when moving a Sprite around.

`drawSprite()` (`ESC[Z13`) only restores the saved background first if the new position overlaps the old one, or if its `erase` flag is set. Drawing a Sprite at a distant position without `erase` leaves the old image on the screen, and the old background can no longer be recovered.

NOTE: Sprites are layered in the order they were first drawn, with later ones on top, and a Sprite keeps its layer until it is freed (hiding it does not change that). `moveSprite()`, `hideSprite()` and `refreshSprites()` erase and redraw overlapping Sprites in the right order for you. Calling `eraseSprite()` and `drawSprite()` by hand on overlapping Sprites risks corrupting the saved backgrounds. Text scrolling and screen clears move pixels under the Sprites without updating their saved backgrounds, so don't mix them with painted Sprites.

### Pixel by Pixel Movement
There is one important consideration in the handling of Sprites (and Tiles) when placing them on the screen. Recall that in design of the VGA system, we have 2 pixels per byte of screen memory. So when we write to an even x coordinate, we are actually also writing the Sprite or Tile data for the pixel in the next column as well (1 byte data transfers). The result would be that even if we called the drawing routine to move the Sprite left or right by 1 pixel, it would remain at the same location on the screen. Basically, all Sprites and Tiles would only be placed on even x coordinates and the smallest movement possible for Sprites would be 2 pixels. Admittedly, at 640x480 resolution, and being a retro implementation, this would be fine.

However, what we do is create a shifted version of the Sprite and Tile bitmap so that _internally_ we can simulate pixel by pixel movement by using the shifted bitmap data. Basically, we have 2 versions of the Sprite bitmap: one for even and one for odd x coordinates. We built the latter one on the fly.

The takeaway from all this is that when creating your Sprites, they should be bounded on the left and right hand sides by a column of transparent pixels, or kept on even x coordinates.

Tiles have no transparency and no saved background. At an odd x coordinate a white column is drawn just left of the Tile and the Tile's rightmost column is not drawn. A Tile that is partly off the left or right edge of the screen is clipped, and the columns left empty on the opposite side are filled white. Keep Tiles on even x coordinates and fully on screen.

![Sprite Bitmap mapping and shifting](../../Images/sprite-bitmap.png)

## Double Buffering
Double buffering can be used to minimize flickering if using the Pi Pico2 (RP2350). By using double buffering, the display can be updated in the background while the foreground is being displayed, reducing the visible flickering. This is particularly useful when performing complex operations or animations that would otherwise cause noticeable screen updates.

Using double buffering is normally not needed, as the VGA system is extremely fast. However, if you are experiencing flickering or performance issues, double buffering can be a useful technique to mitigate these issues.

Double buffering in JJ6502 is completely user-controlled, allowing for unparalleled flexibility. This means that you can choose when to switch between buffers, enabling you to optimize performance for your specific use case. In general the logic is as follows:
 * Enable double buffering via `enableDB()` or the escape `ESC[Z10Z`.
 * At the beginning of the animation loop call `show2drawDB()` (or `ESC[Z8Z`) to copy the current displayed buffer to the drawing buffer (if desired; you can also blank out the drawing buffer and start from scratch if you wish). Any graphics generated after this will be drawn to the drawing buffer.
 * At the end of the loop, signal the VGA system to switch buffers via `switchDB()` (or `ESC[Z9Z`). At the end of the current frame the drawing buffer is presented.
 * Disable double buffering via `disableDB()` or `ESC[Z11Z`.

There are two ways the drawing buffer is presented, chosen when enabling (`setDBSwap()` or the `ESC[Z10;<mode>Z` argument):
 * Copy mode (the default, `ESC[Z10Z`): the drawing buffer is copied to the display buffer during the vertical blank. The drawing buffer keeps its contents, so you can update the frame incrementally.
 * Pointer-swap mode (`ESC[Z10;1Z`): the two buffers trade roles with no copy. The new drawing buffer holds the frame from two frames ago, so redraw the whole frame each time (or re-seed it with `show2drawDB()`).
