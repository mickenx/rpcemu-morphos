/* Sound output for MorphOS, using the device interface of AHI.

   AHI plays in the background, so there is no sound thread. Everything in here
   is called by the emulation thread, which must also be the one that opens and
   closes the device, as the replies are sent to it. */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <exec/memory.h>
#include <exec/io.h>
#include <devices/ahi.h>
#include <proto/exec.h>

#include "rpcemu.h"
#include "sound.h"

/* One request is playing while the other one waits to take over */
#define NUM_REQUESTS	2

static struct Task *sound_task = NULL;		/* The task that opened the device */
static struct MsgPort *sound_port = NULL;
static struct AHIRequest *request[NUM_REQUESTS];
static char *request_buffer[NUM_REQUESTS];
static int request_sent[NUM_REQUESTS];		/* Handed over to AHI, not yet taken back */
static int next_request = 0;
static int device_open = 0;
static uint32_t buffer_size = 0;
static int error_reported = 0;

/**
 * See whether AHI is done with a request, and if so take it back.
 */
static int
request_free(int i)
{
	if (request_sent[i]) {
		if (CheckIO((struct IORequest *) request[i]) == NULL) {
			return 0;
		}
		WaitIO((struct IORequest *) request[i]);
		request_sent[i] = 0;

		if (request[i]->ahir_Std.io_Error != 0 && !error_reported) {
			error_reported = 1;
			printf("Sound: AHI couldn't play, error %d\n",
			       (int) request[i]->ahir_Std.io_Error);
		}
	}
	return 1;
}

/**
 * Open the sound output. If that isn't possible the emulator runs on silently.
 *
 * thread: emulation
 */
void
plt_sound_init(uint32_t bufferlen)
{
	int i;

	sound_task = FindTask(NULL);
	buffer_size = bufferlen;

	sound_port = CreateMsgPort();
	if (sound_port != NULL) {
		request[0] = (struct AHIRequest *) CreateIORequest(sound_port, sizeof(struct AHIRequest));
		request[1] = (struct AHIRequest *) CreateIORequest(sound_port, sizeof(struct AHIRequest));
	}
	for (i = 0; i < NUM_REQUESTS; i++) {
		request_buffer[i] = AllocVec(bufferlen, MEMF_PUBLIC | MEMF_CLEAR);
	}

	if (request[0] != NULL && request[1] != NULL &&
	    request_buffer[0] != NULL && request_buffer[1] != NULL)
	{
		request[0]->ahir_Version = 4;
		if (OpenDevice((CONST_STRPTR) AHINAME, AHI_DEFAULT_UNIT,
		               (struct IORequest *) request[0], 0) == 0)
		{
			device_open = 1;
			/* The second request uses the same opened device */
			request[1]->ahir_Version = 4;
			request[1]->ahir_Std.io_Device = request[0]->ahir_Std.io_Device;
			request[1]->ahir_Std.io_Unit = request[0]->ahir_Std.io_Unit;
			memcpy(request[1]->ahir_Private, request[0]->ahir_Private,
			       sizeof(request[1]->ahir_Private));
		}
	}

	if (!device_open) {
		printf("Sound: couldn't open " AHINAME ", there will be no sound\n");
		sound_thread_close();
	}
}

/**
 * Stop playing and forget what is queued.
 */
void
plt_sound_pause(void)
{
	int i, n;

	/* The last one sent first, so that it doesn't start when the other stops */
	for (n = 1; n <= NUM_REQUESTS; n++) {
		i = (next_request + NUM_REQUESTS - n) % NUM_REQUESTS;
		if (request_sent[i]) {
			if (CheckIO((struct IORequest *) request[i]) == NULL) {
				AbortIO((struct IORequest *) request[i]);
			}
			WaitIO((struct IORequest *) request[i]);
			request_sent[i] = 0;
		}
	}
}

void
plt_sound_restart(void)
{
	/* Starts by itself when there is something to play */
}

/**
 * Is the output open, but with nothing to play?
 */
int
plt_sound_idle(void)
{
	int i, idle = device_open;

	for (i = 0; i < NUM_REQUESTS; i++) {
		if (!request_free(i)) {
			idle = 0;
		}
	}
	return idle;
}

/**
 * @return Number of bytes that can be played now
 */
int32_t
plt_sound_buffer_free(void)
{
	if (!device_open) {
		return (int32_t) buffer_size; /* It will be thrown away */
	}
	return request_free(next_request) ? (int32_t) buffer_size : 0;
}

/**
 * Play a buffer after those already playing. The data is copied.
 *
 * @param samplerate Sample frequency in Hz
 * @param buffer     16-bit stereo samples in host byte order
 * @param length     Length in bytes
 */
void
plt_sound_buffer_play(uint32_t samplerate, const char *buffer, uint32_t length)
{
	const int previous = (next_request + NUM_REQUESTS - 1) % NUM_REQUESTS;
	struct AHIRequest *req = request[next_request];

	if (!device_open || length > buffer_size || !request_free(next_request)) {
		return;
	}

	memcpy(request_buffer[next_request], buffer, length);

	req->ahir_Std.io_Message.mn_Node.ln_Pri = 0;
	req->ahir_Std.io_Command = CMD_WRITE;
	req->ahir_Std.io_Data    = request_buffer[next_request];
	req->ahir_Std.io_Length  = length;
	req->ahir_Std.io_Offset  = 0;
	req->ahir_Type           = AHIST_S16S;
	req->ahir_Frequency      = samplerate;
	req->ahir_Volume         = 0x10000;	/* Full */
	req->ahir_Position       = 0x8000;	/* Centre */
	/* Start when the previous one ends, if it hasn't already */
	req->ahir_Link           = request_free(previous) ? NULL : request[previous];

	SendIO((struct IORequest *) req);
	request_sent[next_request] = 1;
	next_request = (next_request + 1) % NUM_REQUESTS;
}

/* There is no sound thread, these are what sound.c calls instead */

void
sound_thread_start(void)
{
}

void
sound_thread_wakeup(void)
{
	sound_buffer_update();
}

/**
 * Stop the sound and close the output. Does nothing when called by another
 * thread than the one that opened it.
 *
 * thread: emulation
 */
void
sound_thread_close(void)
{
	int i;

	if (sound_task == NULL || sound_task != FindTask(NULL)) {
		return;
	}

	if (device_open) {
		plt_sound_pause();
		CloseDevice((struct IORequest *) request[0]);
		device_open = 0;
	}
	for (i = 0; i < NUM_REQUESTS; i++) {
		if (request[i] != NULL) {
			DeleteIORequest((struct IORequest *) request[i]);
			request[i] = NULL;
		}
		if (request_buffer[i] != NULL) {
			FreeVec(request_buffer[i]);
			request_buffer[i] = NULL;
		}
	}
	if (sound_port != NULL) {
		DeleteMsgPort(sound_port);
		sound_port = NULL;
	}
	sound_task = NULL;
}
