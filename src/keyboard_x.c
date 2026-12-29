/*
  RPCEmu - An Acorn system emulator

  Copyright (C) 2017 Matthew Howkins

  This program is free software; you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation; either version 2 of the License, or
  (at your option) any later version.

  This program is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this program; if not, write to the Free Software
  Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 */
#include <stddef.h>
#include <stdint.h>

#include <devices/rawkeycodes.h>

typedef struct {
	uint32_t	native_scancode;	// MorphOS raw key code
	uint8_t		set_2[8];		// PS/2 Set 2 make code
} KeyMapInfo;

static const KeyMapInfo key_map[] = {
	{ RAWKEY_ESCAPE,       { 0x76 } },	// Escape
	{ RAWKEY_F1,           { 0x05 } },	// F1
	{ RAWKEY_F2,           { 0x06 } },	// F2
	{ RAWKEY_F3,           { 0x04 } },	// F3
	{ RAWKEY_F4,           { 0x0c } },	// F4
	{ RAWKEY_F5,           { 0x03 } },	// F5
	{ RAWKEY_F6,           { 0x0b } },	// F6
	{ RAWKEY_F7,           { 0x83 } },	// F7
	{ RAWKEY_F8,           { 0x0a } },	// F8
	{ RAWKEY_F9,           { 0x01 } },	// F9
	{ RAWKEY_F10,          { 0x09 } },	// F10
	{ RAWKEY_F11,          { 0x78 } },	// F11
	{ RAWKEY_F12,          { 0x07 } },	// F12
	{ RAWKEY_PRTSCREEN,    { 0xe0, 0x7c } },	// Print Screen
	{ RAWKEY_SCRLOCK,      { 0x7e } },	// Scroll Lock
	{ RAWKEY_PAUSE,        { 0xe1, 0x14, 0x77, 0xe1, 0xf0, 0x14, 0xf0, 0x77 } },	// Break

	{ RAWKEY_TILDE,        { 0x0e } },	// ` (left of 1)
	{ RAWKEY_1,            { 0x16 } },	// 1
	{ RAWKEY_2,            { 0x1e } },	// 2
	{ RAWKEY_3,            { 0x26 } },	// 3
	{ RAWKEY_4,            { 0x25 } },	// 4
	{ RAWKEY_5,            { 0x2e } },	// 5
	{ RAWKEY_6,            { 0x36 } },	// 6
	{ RAWKEY_7,            { 0x3d } },	// 7
	{ RAWKEY_8,            { 0x3e } },	// 8
	{ RAWKEY_9,            { 0x46 } },	// 9
	{ RAWKEY_0,            { 0x45 } },	// 0
	{ RAWKEY_MINUS,        { 0x4e } },	// -
	{ RAWKEY_EQUAL,        { 0x55 } },	// =
	{ RAWKEY_BACKSPACE,    { 0x66 } },	// Backspace

	{ RAWKEY_TAB,          { 0x0d } },	// Tab
	{ RAWKEY_Q,            { 0x15 } },	// Q
	{ RAWKEY_W,            { 0x1d } },	// W
	{ RAWKEY_E,            { 0x24 } },	// E
	{ RAWKEY_R,            { 0x2d } },	// R
	{ RAWKEY_T,            { 0x2c } },	// T
	{ RAWKEY_Y,            { 0x35 } },	// Y
	{ RAWKEY_U,            { 0x3c } },	// U
	{ RAWKEY_I,            { 0x43 } },	// I
	{ RAWKEY_O,            { 0x44 } },	// O
	{ RAWKEY_P,            { 0x4d } },	// P
	{ RAWKEY_LBRACKET,     { 0x54 } },	// [
	{ RAWKEY_RBRACKET,     { 0x5b } },	// ]
	{ RAWKEY_RETURN,       { 0x5a } },	// Return

	{ RAWKEY_CAPSLOCK,     { 0x58 } },	// Caps Lock
	{ RAWKEY_A,            { 0x1c } },	// A
	{ RAWKEY_S,            { 0x1b } },	// S
	{ RAWKEY_D,            { 0x23 } },	// D
	{ RAWKEY_F,            { 0x2b } },	// F
	{ RAWKEY_G,            { 0x34 } },	// G
	{ RAWKEY_H,            { 0x33 } },	// H
	{ RAWKEY_J,            { 0x3b } },	// J
	{ RAWKEY_K,            { 0x42 } },	// K
	{ RAWKEY_L,            { 0x4b } },	// L
	{ RAWKEY_SEMICOLON,    { 0x4c } },	// ;
	{ RAWKEY_QUOTE,        { 0x52 } },	// '
	{ RAWKEY_2B,           { 0x5d } },	// Next to Return (ISO keyboards)
	{ RAWKEY_BACKSLASH,    { 0x5d } },	// Backslash (US keyboards)

	{ RAWKEY_LSHIFT,       { 0x12 } },	// Left Shift
	{ RAWKEY_LESSGREATER,  { 0x61 } },	// Next to Left Shift (ISO keyboards)
	{ RAWKEY_Z,            { 0x1a } },	// Z
	{ RAWKEY_X,            { 0x22 } },	// X
	{ RAWKEY_C,            { 0x21 } },	// C
	{ RAWKEY_V,            { 0x2a } },	// V
	{ RAWKEY_B,            { 0x32 } },	// B
	{ RAWKEY_N,            { 0x31 } },	// N
	{ RAWKEY_M,            { 0x3a } },	// M
	{ RAWKEY_COMMA,        { 0x41 } },	// ,
	{ RAWKEY_PERIOD,       { 0x49 } },	// .
	{ RAWKEY_SLASH,        { 0x4a } },	// /
	{ RAWKEY_RSHIFT,       { 0x59 } },	// Right Shift

	{ RAWKEY_LCONTROL,     { 0x14 } },	// Ctrl (MorphOS has one code for both)
	{ RAWKEY_LALT,         { 0x11 } },	// Left Alt
	{ RAWKEY_RALT,         { 0x11 } },	// Right Alt, sent as Left Alt: { 0xe0, 0x11 } doesn't give @ etc. in RISC OS
	{ RAWKEY_SPACE,        { 0x29 } },	// Space
	{ RAWKEY_LAMIGA,       { 0xe0, 0x1f } },	// Left Win
	{ RAWKEY_RAMIGA,       { 0xe0, 0x27 } },	// Right Win

	{ RAWKEY_INSERT,       { 0xe0, 0x70 } },	// Insert
	{ RAWKEY_DELETE,       { 0xe0, 0x71 } },	// Delete
	{ RAWKEY_HOME,         { 0xe0, 0x6c } },	// Home
	{ RAWKEY_END,          { 0xe0, 0x69 } },	// End
	{ RAWKEY_PAGEUP,       { 0xe0, 0x7d } },	// Page Up
	{ RAWKEY_PAGEDOWN,     { 0xe0, 0x7a } },	// Page Down
	{ RAWKEY_UP,           { 0xe0, 0x75 } },	// Up
	{ RAWKEY_DOWN,         { 0xe0, 0x72 } },	// Down
	{ RAWKEY_LEFT,         { 0xe0, 0x6b } },	// Left
	{ RAWKEY_RIGHT,        { 0xe0, 0x74 } },	// Right

	{ RAWKEY_NUMLOCK,      { 0x77 } },	// Keypad Num Lock
	{ RAWKEY_KP_DIVIDE,    { 0xe0, 0x4a } },	// Keypad /
	{ RAWKEY_KP_MULTIPLY,  { 0x7c } },	// Keypad *
	{ RAWKEY_KP_MINUS,     { 0x7b } },	// Keypad -
	{ RAWKEY_KP_PLUS,      { 0x79 } },	// Keypad +
	{ RAWKEY_KP_ENTER,     { 0xe0, 0x5a } },	// Keypad Enter
	{ RAWKEY_KP_DECIMAL,   { 0x71 } },	// Keypad .
	{ RAWKEY_KP_0,         { 0x70 } },	// Keypad 0
	{ RAWKEY_KP_1,         { 0x69 } },	// Keypad 1
	{ RAWKEY_KP_2,         { 0x72 } },	// Keypad 2
	{ RAWKEY_KP_3,         { 0x7a } },	// Keypad 3
	{ RAWKEY_KP_4,         { 0x6b } },	// Keypad 4
	{ RAWKEY_KP_5,         { 0x73 } },	// Keypad 5
	{ RAWKEY_KP_6,         { 0x74 } },	// Keypad 6
	{ RAWKEY_KP_7,         { 0x6c } },	// Keypad 7
	{ RAWKEY_KP_8,         { 0x75 } },	// Keypad 8
	{ RAWKEY_KP_9,         { 0x7d } },	// Keypad 9
};

const uint8_t *
keyboard_map_key(uint32_t native_scancode)
{
	size_t k;

	/* No end marker in the table: 0 is a real key (RAWKEY_TILDE) */
	for (k = 0; k < sizeof(key_map) / sizeof(key_map[0]); k++) {
		if (key_map[k].native_scancode == native_scancode) {
			
			return key_map[k].set_2;
		}
	}
	return NULL;
}
