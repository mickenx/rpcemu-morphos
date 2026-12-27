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

#include <assert.h>
#include <errno.h>
#include <signal.h>
#include <string.h>

#include <pthread.h>
//#include <sys/statfs.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <sys/wait.h>

#include <dos/dos.h>
#include <proto/dos.h>

#include "rpcemu.h"
#include "mem.h"
#include "sound.h"
#include "vidc20.h"




/**
 * Return disk space information about a file system.
 *
 * @param path Pathname of object within file system
 * @param d    Pointer to disk_info structure that will be filled in
 * @return     On success 1 is returned, on error 0 is returned
 */
int
path_disk_info(const char *path, disk_info *d)
{
	struct InfoData info __attribute__((aligned(8)));
	BPTR lock;
	LONG ok = 0;

	d->size = 0;
	d->free = 0;

	lock = Lock((STRPTR) path, SHARED_LOCK);
	if (lock) {
		ok = Info(lock, &info);
		UnLock(lock);
	}
	if (!ok) {
		return 0;
	}

	/* The fields are LONG, but block counts can use all 32 bits */
	const uint32_t blocks = (uint32_t) info.id_NumBlocks;
	const uint32_t used   = (uint32_t) info.id_NumBlocksUsed;
	const uint32_t bytes  = (uint32_t) info.id_BytesPerBlock;

	d->size = (uint64_t) blocks * bytes;
	if (used < blocks) {
		d->free = (uint64_t) (blocks - used) * bytes;
	}
	return 1;
}

/**
 * Log details about the current Operating System version.
 *
 * This function should work on all Unix and Unix-like systems.
 *
 * Called during program start-up.
 */
void
rpcemu_log_os(void)
{
	/*
	struct utsname u;

	if (uname(&u) == -1) {
		rpclog("OS: Could not determine: %s\n", strerror(errno));
		return;
	}

	rpclog("OS: SysName = %s\n", u.sysname);
	rpclog("OS: Release = %s\n", u.release);
	rpclog("OS: Version = %s\n", u.version);
	rpclog("OS: Machine = %s\n", u.machine);
*/
	}


