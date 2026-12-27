#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <sys/stat.h>

#include <dos/dos.h>
#include <proto/dos.h>

#include "hostfs_internal.h"

/** Start of AmigaDOS dates, 1 January 1978, in seconds since 1970 */
#define AMIGA_EPOCH	(2922 * 86400)

/**
 * Convert ADFS time-stamped Load-Exec addresses to the equivalent time_t.
 *
 * @param load RISC OS load address (assumed to be time-stamped)
 * @param exec RISC OS exec address (assumed to be time-stamped)
 * @return Time converted to time_t format
 *
 * Code adapted from fs/adfs/inode.c from Linux licensed under GPL2.
 * Copyright (C) 1997-1999 Russell King
 */
static time_t
hostfs_adfs2host_time(uint32_t load, uint32_t exec)
{
	uint32_t high = load << 24;
	uint32_t low  = exec;

	high |= low >> 8;
	low &= 0xff;

	if (high < 0x336e996a) {
		/* Too early */
		return 0;
	} else if (high >= 0x656e9969) {
		/* Too late */
		return 0x7ffffffd;
	}

	high -= 0x336e996a;
	return (((high % 100) << 8) + low) / 100 + (high / 100 << 8);
}

/**
 * Read information about an object.
 *
 * @param host_pathname Full Host path to object
 * @param object_info   Return object info (filled-in)
 */
void
hostfs_read_object_info_platform(const char *host_pathname,
                                 risc_os_object_info *object_info)
{
	struct stat info;
	uint32_t low, high;

	assert(host_pathname != NULL);
	assert(object_info != NULL);

	if (stat(host_pathname, &info)) {
		/* Error reading info about the object */

		switch (errno) {
		case ENOENT: /* Object not found */
		case ENOTDIR: /* A path component is not a directory */
			object_info->type = OBJECT_TYPE_NOT_FOUND;
			break;

		default:
			/* Other error */
			fprintf(stderr,
			        "hostfs_read_object_info_platform() could not stat() \'%s\': %s %d\n",
			        host_pathname, strerror(errno), errno);
			object_info->type = OBJECT_TYPE_NOT_FOUND;
			break;
		}

		return;
	}

	/* We were able to read about the object */
	if (S_ISREG(info.st_mode)) {
		object_info->type = OBJECT_TYPE_FILE;
	} else if (S_ISDIR(info.st_mode)) {
		object_info->type = OBJECT_TYPE_DIRECTORY;
	} else {
		/* Treat types other than file or directory as not found */
		object_info->type = OBJECT_TYPE_NOT_FOUND;
		return;
	}

	low  = (uint32_t) ((info.st_mtime & 255) * 100);
	high = (uint32_t) ((info.st_mtime / 256) * 100 + (low >> 8) + 0x336e996a);

	/* If the file has filetype and timestamp, additional values will need to be filled in later */
	object_info->load = (high >> 24);
	object_info->exec = (low & 0xff) | (high << 8);

	object_info->length = info.st_size;
}

/**
 * Apply the timestamp to the supplied host object
 *
 * @param host_path Full path to object (file or dir) in host format
 * @param load      RISC OS load address (must contain time-stamp)
 * @param exec      RISC OS exec address (must contain time-stamp)
 */
void
hostfs_object_set_timestamp_platform(const char *host_path, uint32_t load, uint32_t exec)
{
	const time_t wanted = hostfs_adfs2host_time(load, exec);
	time_t local = wanted;
	int i;

	/* AmigaDOS dates start in 1978 */
	if (wanted < AMIGA_EPOCH) {
		return;
	}

	/* AmigaDOS dates are in local time, but stat() returns UTC. Rather than
	   duplicating its time zone and daylight saving rules, see what it makes
	   of the date and correct for the difference. */
	for (i = 0; i < 3; i++) {
		struct DateStamp ds;
		struct stat info;
		const time_t t = local - AMIGA_EPOCH;

		if (t < 0) {
			return;
		}
		ds.ds_Days   = t / 86400;
		ds.ds_Minute = (t % 86400) / 60;
		ds.ds_Tick   = (t % 60) * TICKS_PER_SECOND;

		if (!SetFileDate((CONST_STRPTR) host_path, &ds) || stat(host_path, &info) != 0) {
			fprintf(stderr, "HostFS could not set the date of '%s'\n", host_path);
			return;
		}

		/* Some filesystems only store even seconds */
		if (info.st_mtime >= wanted - 1 && info.st_mtime <= wanted + 1) {
			return;
		}
		local += wanted - info.st_mtime;
	}
}
