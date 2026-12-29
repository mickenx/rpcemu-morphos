/*
  RPCEmu - An Acorn system emulator

  The screen modes of the host as a monitor type for RISC OS

  This program is free software; you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation; either version 2 of the License, or
  (at your option) any later version.
*/
#ifndef MONITOR_FILE_H
#define MONITOR_FILE_H

#define MONITOR_FILE_SIZES 64 /**< Most screen sizes there can be */

typedef struct {
	int count;
	struct {
		int width, height;
	} size[MONITOR_FILE_SIZES];
} MonitorSizes;

extern void monitor_file_add(MonitorSizes *sizes, int width, int height);
extern int monitor_file_write(const MonitorSizes *sizes);

#endif /* MONITOR_FILE_H */
