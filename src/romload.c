/*
  RPCEmu - An Acorn system emulator

  Copyright (C) 2005-2010 Sarah Walker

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

/* ROM loader */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "rpcemu.h"
#include "mem.h"
#include "romload.h"

/* Website with help on finding romimages */
#define ROM_WEB_SITE "http://www.marutan.net/rpcemu"

#define ROM_WEB_SITE_STRING "For information on how to acquire ROM images please visit\n" ROM_WEB_SITE

typedef struct {
	uint32_t	addr_data;	///< Address to try matching data
	uint32_t	data[4];	///< Data that must match
	uint32_t	addr_replace;	///< Address of replacement data
	uint32_t	replace;	///< Replacement data
	const char	*comment;	///< Comment that will be added to logfile
} rom_patch_t;

static const rom_patch_t rom_patch[] = {
	// Patching for 8MB VRAM
	{ 0x138c0, { 0xe3a00402, 0xe2801004, 0xeb000128, 0x03a06002 }, 0x138cc, 0x03a06008, "8MB VRAM RISC OS 3.50" },
	{ 0x1411c, { 0xe3a00402, 0xe2801004, 0xeb000122, 0x03a06002 }, 0x14128, 0x03a06008, "8MB VRAM RISC OS 3.60" },
	{ 0x15874, { 0xe3a00402, 0xe2801004, 0xeb000143, 0x03a06002 }, 0x15880, 0x03a06008, "8MB VRAM RISC OS 3.70" },
	{ 0x15898, { 0xe3a00402, 0xe2801004, 0xeb000143, 0x03a06002 }, 0x158a4, 0x03a06008, "8MB VRAM RISC OS 3.71" },
	{ 0x14744, { 0xe3a00402, 0xe2801004, 0xeb000148, 0x03a06002 }, 0x14750, 0x03a06008, "8MB VRAM RISC OS 4.02" },
	{ 0x148e8, { 0xe3a00402, 0xe2801004, 0xeb0001ae, 0x03a06002 }, 0x148f4, 0x03a06008, "8MB VRAM RISC OS 4.04" },
	{ 0x14150, { 0xe3a00402, 0xe2801004, 0xeb0001ad, 0x03a06002 }, 0x1415c, 0x03a06008, "8MB VRAM RISC OS 4.29" },
	{ 0x1473c, { 0xe3a00402, 0xe2801004, 0xeb0001ad, 0x03a06002 }, 0x14748, 0x03a06008, "8MB VRAM RISC OS 4.33" },
	{ 0xe504,  { 0xe3a00402, 0xe2801004, 0xeb0001ad, 0x03a06002 }, 0xe510,  0x03a06008, "8MB VRAM RISC OS 4.37" },
	{ 0xe248,  { 0xe3a00402, 0xe2801004, 0xeb0001ae, 0x03a06002 }, 0xe254,  0x03a06008, "8MB VRAM RISC OS 4.39" },
	{ 0x8a764, { 0xe1a00001, 0xe2801004, 0xeb00000d, 0x03a06002 }, 0x8a770, 0x03a06008, "8MB VRAM RISC OS 6.02" },
};

/**
 * Scan through the table of ROM patches, looking for a match with the current
 * ROM. If a match is found, make the required change and log the patch name.
 */
static void
romload_patch(void)
{
	const rom_patch_t *p;
	size_t i;

	for (i = 0, p = rom_patch; i < sizeof(rom_patch) / sizeof(rom_patch[0]); i++, p++) {
		uint32_t addr = p->addr_data;
		const uint32_t *data = p->data;

		if (rom[addr >> 2] == data[0] &&
		    rom[(addr + 4) >> 2] == data[1] &&
		    rom[(addr + 8) >> 2] == data[2] &&
		    rom[(addr + 12) >> 2] == data[3])
		{
			// Patch the data
			rom[p->addr_replace >> 2] = p->replace;

			// Log the patch
			rpclog("romload: ROM patch applied: %s\n", p->comment);
		}
	}
}

/**
 * RISC OS 5 looks if there is more than 2 MB VRAM, and then takes it for granted
 * that it is 8 MB. Make that 16 MB, the most there is room for in the memory map
 * of a RiscPC.
 *
 * @return 0 if this ROM doesn't have this code
 */
static int
romload_patch_vram16(void)
{
	uint32_t a;

	for (a = 0; a < 0x10000 >> 2; a++) {
		if (rom[a]     == 0xe3a00402 &&                /* MOV   r0, #0x02000000 */
		    rom[a + 3] == 0xe2801501 &&                /* ADD   r1, r0, #4MB */
		    (rom[a + 4] & 0xff000000) == 0xeb000000 && /* BL    <are they different?> */
		    rom[a + 5] == 0x03a06008)                  /* MOVEQ r6, #8 */
		{
			rom[a + 5] = 0x03a06010;               /* MOVEQ r6, #16 */
			return 1;
		}
	}
	return 0;
}

/**
 * Load the ROM image, calls fatal() on error.
 */
void
loadroms(void)
{
	static const char filename[] = "roms/riscos.rom";
	FILE *f;
	long len;
	int pos;
	int c;

	f = fopen(filename, "rb");
	if (f == NULL) {
		fatal("Can't open ROM file '%s': %s\n\n" ROM_WEB_SITE_STRING,
		      filename, strerror(errno));
	}

	/* Calculate file size */
	if (fseek(f, 0, SEEK_END) != 0 || (len = ftell(f)) < 0) {
		fatal("Error reading size of ROM file '%s': %s", filename, strerror(errno));
	}
	rewind(f);

	/* Reject ROMs that are not sensible sizes
	 * Allow 2MB (RISC OS 3.50)
	 *       4MB (RISC OS 3.60 -> Half way through Select)
	 *       6MB (Later Select)
	 *       8MB (Current maximum)
	 */
	if (len != (2 * 1024 * 1024) && len != (4 * 1024 * 1024)
	    && len != (6 * 1024 * 1024) && len != (8 * 1024 * 1024))
	{
		fatal("ROM file '%s' has an unsupported size: expecting 2MB, 4MB, 6MB or 8MB, got %ld bytes",
		      filename, len);
	}

	/* Read file data, anything after it reads as zero */
	memset(romb, 0, ROMSIZE);
	if (fread(romb, 1, (size_t) len, f) != (size_t) len) {
		fatal("Error reading from ROM file '%s'", filename);
	}
	fclose(f);
	pos = (int) len;

	printf("romload: Loaded '%s', %d MB\n", filename, pos / 1048576);

#ifdef _RPCEMU_BIG_ENDIAN
	/* Endian swap */
	for (c = 0; c < pos; c += 4) {
		uint32_t temp = rom[c >> 2];

		rom[c >> 2] = (temp >> 24) |
		              ((temp >> 8) & 0x0000ff00) |
		              ((temp << 8) & 0x00ff0000) |
		              (temp << 24);
	}
#endif

	/* Patch ROM  */
	romload_patch();
	if (mem_vram_size == 16) {
		if (romload_patch_vram16()) {
			printf("Video memory: 16 MB\n");
		} else {
			printf("Video memory: 8 MB, this ROM can't use 16 MB\n");
			mem_vram_size = 8;
		}
	}

	/* Patch Netstation versions of NCOS to bypass the results of the POST that we currently fail */
	/* NCOS 0.10 */
	if (rom[0x2714 >> 2] == 0xe1d70000) {
		rom[0x2714 >> 2] = 0xe3b00000; /* MOVS r0, #0 */
		rom[0x2794 >> 2] = 0xe3b00000; /* MOVS r0, #0 */
	}

	/* NCOS 1.06/1.11 */
	if (rom[0x26f0 >> 2] == 0xe1d70000) {
		rom[0x26f0 >> 2] = 0xe3b00000; /* MOVS r0, #0 */
		rom[0x2750 >> 2] = 0xe3b00000; /* MOVS r0, #0 */
	}
}
