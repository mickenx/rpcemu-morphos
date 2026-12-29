/*
  RPCEmu - An Acorn system emulator

  The screen modes of the host as a monitor type for RISC OS

  This program is free software; you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation; either version 2 of the License, or
  (at your option) any later version.
*/

/* RISC OS reads the screen modes a monitor can show from a "monitor definition
   file". The ones to choose from are in a directory of !Boot. This writes one
   with the screen sizes of the host, to be selected in !Configure. */

#include <stdio.h>
#include <string.h>

#include "mem.h"
#include "monitor-file.h"

#define MONITOR_DIRECTORY	"hostfs/!Boot/Resources/Configure/Monitors"
/* No space in the name: it is used in a command of RISC OS */
#define MONITOR_FILE		MONITOR_DIRECTORY "/MorphOS-built-in,fff"

/* The video driver of RISC OS 5 refuses more than 110 MHz. The rate only has to
   be acceptable, the emulator shows the picture whatever the timing is. */
#define MAX_PIXEL_RATE	110000

/**
 * Add a screen size, unless it is there already or RISC OS can't use it. The
 * list is kept sorted.
 */
void
monitor_file_add(MonitorSizes *sizes, int width, int height)
{
	int i, k;

	/* Smaller ones are shown with double size pixels by RISC OS programs.
	   The width has to be even, and 256 colours have to fit in the VRAM. */
	if (width < 640 || height < 400 || width > 4096 || height > 4096 ||
	    (width & 1) != 0 || width * height > mem_vram_size * 1024 * 1024)
	{
		return;
	}
	for (i = 0; i < sizes->count; i++) {
		if (sizes->size[i].width == width && sizes->size[i].height == height) {
			return;
		}
		if (sizes->size[i].width > width ||
		    (sizes->size[i].width == width && sizes->size[i].height > height))
		{
			break;
		}
	}
	if (sizes->count == MONITOR_FILE_SIZES) {
		return;
	}
	for (k = sizes->count; k > i; k--) {
		sizes->size[k] = sizes->size[k - 1];
	}
	sizes->size[i].width = width;
	sizes->size[i].height = height;
	sizes->count++;
}

/**
 * Add the text for one screen mode.
 *
 * @param visible Is it in the list of the display manager? The others can only
 *                be used by programs
 * @return New length of the text
 */
static size_t
add_mode(char *text, size_t length, size_t size, int width, int height, int visible)
{
	/* Sync, back porch, border, display, border, front porch */
	const int total = (width + 32 + 80 + 48) * (height + 5 + 23 + 3);
	int rate = (int) ((long long) total * 60 / 1000) + 1;
	char name[32] = "";
	int n;

	if (rate > MAX_PIXEL_RATE) {
		rate = MAX_PIXEL_RATE;
	}
	if (visible) {
		snprintf(name, sizeof(name), "%d\xa0x\xa0%d", width, height);
	}
	n = snprintf(text + length, size - length,
	             "\n# %d x %d\nstartmode\nmode_name:%s\nx_res:%d\ny_res:%d\npixel_rate:%d\n"
	             "h_timings:32,80,0,%d,0,48\nv_timings:5,23,0,%d,0,3\nsync_pol:0\nendmode\n",
	             width, height, name, width, height, rate, width, height);
	if (n < 0 || (size_t) n >= size - length) {
		text[length] = '\0';
		return length;
	}
	return length + n;
}

/**
 * Write the file, if there is a !Boot for it and it isn't there already.
 *
 * @return 0 if there is no (new) file because of an error
 */
int
monitor_file_write(const MonitorSizes *sizes)
{
	/* Used by old programs, not for the desktop */
	static const int old_modes[][2] = {
		{ 320, 256 }, { 320, 480 }, { 640, 256 }, { 640, 480 }, { 640, 512 }
	};
	static char text[20000], old[20000];
	size_t length, old_length;
	unsigned o;
	int i;
	FILE *f;

	if (sizes->count == 0) {
		return 0;
	}

	length = (size_t) snprintf(text, sizeof(text),
	                           "# Written by RPCEmu every time it is started, changes will be lost\n"
	                           "# The screen modes of MorphOS\n\n"
	                           "file_format:1\nmonitor_title:MorphOS-built in\nDPMS_state:0\n");
	for (o = 0; o < sizeof(old_modes) / sizeof(old_modes[0]); o++) {
		for (i = 0; i < sizes->count; i++) {
			if (sizes->size[i].width == old_modes[o][0] && sizes->size[i].height == old_modes[o][1]) {
				break;
			}
		}
		if (i == sizes->count) {
			length = add_mode(text, length, sizeof(text), old_modes[o][0], old_modes[o][1], 0);
		}
	}
	for (i = 0; i < sizes->count; i++) {
		length = add_mode(text, length, sizeof(text), sizes->size[i].width, sizes->size[i].height, 1);
	}

	f = fopen(MONITOR_FILE, "rb");
	if (f != NULL) {
		old_length = fread(old, 1, sizeof(old), f);
		fclose(f);
		if (old_length == length && memcmp(old, text, length) == 0) {
			return 1;
		}
	}

	/* Fails if there is no such directory, then there is nothing to add it to */
	f = fopen(MONITOR_FILE, "wb");
	if (f == NULL) {
		return 0;
	}
	old_length = fwrite(text, 1, length, f);
	if (fclose(f) != 0 || old_length != length) {
		remove(MONITOR_FILE); /* No half files */
		return 0;
	}
	return 1;
}
