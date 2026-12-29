
#include <stdio.h>
#include <stdarg.h>
#include <pthread.h>
//#include "arm.h"
//#include <time.h>
//#include "rpcemu.h"
#include "romload.h"
#include "mem.h"
#include "cp15.h"
#include "jit-ppc.h"
#include "mem.h"
#include "vidc20.h"
#include "keyboard.h"
#include "sound.h"
#include "network.h"
#include "network-nat.h"
#include "network-morphos.h"
#include "mem.h"
#include "iomd.h"
#include "ide.h"
#include <math.h>
#include "cmos.h"
#include "superio.h"
#include "i8042.h"
#include "romload.h"
#include "cp15.h"
#include "cdrom-iso.h"
#include "podulerom.h"
#include "podules.h"
#include "fdc.h"
#include "disc.h"
#include "disc-blank.h"
#include "hostfs.h"
#include "monitor-file.h"
#include <clib/macros.h>
#include <intuition/intuition.h>
#include <intuition/extensions.h>
#include <intuition/monitorclass.h>
#include <intuition/pointerclass.h>
#include <cybergraphx/cybergraphics.h>
#include <exec/types.h>
#include <exec/memory.h>
#include <exec/system.h>
#include <exec/tasks.h>
#include <devices/timer.h>
#include <devices/rawkeycodes.h>
#include <proto/dos.h>
#include <proto/exec.h>
#include <proto/layers.h>
#include <proto/alib.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/icon.h>
#include <workbench/startup.h>
#include <workbench/workbench.h>
#include <proto/graphics.h>
#include <proto/intuition.h>
#include <proto/gadtools.h>
#include <libraries/gadtools.h>
#include <proto/utility.h>
#include <proto/asl.h>
#include <proto/muimaster.h>
#include <mui/Aboutbox_mcc.h>
#include <exec/io.h>

#include <clib/debug_protos.h>

#include <clib/exec_protos.h>
#include <clib/alib_protos.h>
#include <clib/dos_protos.h>

#include <proto/intuition.h>
#include <proto/graphics.h>
#include <proto/cybergraphics.h>
#include <proto/timer.h>

#include <stdio.h>
#include <time.h>
#include <sys/time.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "arm.h"

#define REG(x)

#ifndef DISPATCHER
#define DISPATCHER(Name) \
static ULONG Name##_Dispatcher(void); \
struct EmulLibEntry GATE ##Name##_Dispatcher = { TRAP_LIB, 0, (void (*)(void)) Name##_Dispatcher }; \
static ULONG Name##_Dispatcher(void) { struct IClass *cl=(struct IClass*)REG_A0; Msg msg=(Msg)REG_A1; Object *obj=(Object*)REG_A2;
#define DISPATCHER_REF(Name) &GATE##Name##_Dispatcher
#define DISPATCHER_END }
#endif

#if defined __MAXON__ || defined __GNUC__
	#define ASM
	#define SAVEDS
	#else
	#define ASM    __asm
	#define SAVEDS __saveds
#endif 

#define eR "\033r"
#define eC "\033c"
#define eL "\033l"

#define eN "\033n"
#define eB "\033b"
#define eI "\033i"

#define ePB "\0332"
#define ePW "\0338"

struct BitMap *bm;
static pthread_t time_thread;
static pthread_cond_t video_cond = PTHREAD_COND_INITIALIZER;
static pthread_cond_t video_cond2 = PTHREAD_COND_INITIALIZER;
static pthread_mutex_t video_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t video_mutex2 = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t timer_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_t video_thread,video_thread2,video_thread3;
static BOOL emu_thread_started = FALSE;   /* video_thread3 is running */
static BOOL video_thread_started = FALSE; /* video_thread2 is running */
static BOOL video_wakeup = FALSE;         /* Frame waiting to be drawn, protected by video_mutex */
struct timerequest  *bd_TimerRequest;
	int mx, my;
void delete_timer(struct timerequest *);
struct timerequest *create_timer(ULONG);

#ifdef DEVICES_TIMER_H_TIMEVAL_CAMELCASE
 struct TimeVal time_delay(struct TimeVal *, LONG);
 void wait_for_timer(struct timerequest *, struct TimeVal *);
#else
 struct timeval time_delay(struct timeval *, LONG);
 void wait_for_timer(struct timerequest *, struct timeval *);
#endif

static uint64_t delaytime=0;
static uint64_t video_timer_next=0;
static uint64_t videodelay=0;
static void* 
vidcthreadrunner3(void *threadid);
static void *
emulation_thread(void *threadid);
static void *
vidcthreadrunner2(void *threadid);
extern struct Library     *TimerBase;
struct Library	*ExecBase;
struct Library *LayersBase = NULL;
int drawscrc = 0;
clock_t timerclock;
volatile int running1,running2;
int stop1,stop2;
struct timerequest *tr;
volatile BOOL working;
uint64_t iomdtimer=2000;
struct MsgPort *winport;
uint64_t videonext;
volatile double mips; /* Written by the emulation thread, once a second */
/*
typedef enum {
	DONT_KNOW = -1,
	INSIDE_WINDOW,
	OUTSIDE_WINDOW
} POINTER_STATE;
*/

/* Methods of our own class */
#define MUIM_RPCEmu_Resize (TAG_USER | 0x52500001) /* Fit the window to a new screen mode */
#define MUIM_RPCEmu_Mips   (TAG_USER | 0x52500003) /* Show a new MIPS value */
#define MUIM_RPCEmu_Fullscreen (TAG_USER | 0x52500004) /* Swap between window and fullscreen */
#define MUIM_RPCEmu_CheckSize (TAG_USER | 0x52500006) /* Look if the window has the right size */
#define MUIM_RPCEmu_DiscError (TAG_USER | 0x52500005) /* A disc image couldn't be loaded */

struct MUIP_RPCEmu_DiscError { ULONG MethodID; LONG drive; const char *reason; };

/* The menu */
enum {
	ID_RESET = 1, ID_ABOUT, ID_ABOUTMUI, ID_ICONIFY, ID_DISC0, ID_DISC1,
	ID_BLANK0,					/* And the other types of disc */
	ID_BLANK1 = ID_BLANK0 + DISC_BLANK_TYPES,
	ID_BLANK_END = ID_BLANK1 + DISC_BLANK_TYPES
};

/* The types of disc, in the order of disc-blank.c */
#define BLANK_ITEMS(id) \
	{ NM_SUB,   "ADFS E 800K...",   0,   0, 0, (APTR) ((id) + 0) }, \
	{ NM_SUB,   "ADFS F 1600K...",  0,   0, 0, (APTR) ((id) + 1) }, \
	{ NM_SUB,   "ADFS L 640K...",   0,   0, 0, (APTR) ((id) + 2) }, \
	{ NM_SUB,   "DOS 720K...",      0,   0, 0, (APTR) ((id) + 3) }, \
	{ NM_SUB,   "DOS 1440K...",     0,   0, 0, (APTR) ((id) + 4) }

static struct NewMenu menu[] =
{
	{ NM_TITLE, "Project",          0,   0, 0, NULL },
	{ NM_ITEM,  "Reset",            0,   0, 0, (APTR) ID_RESET },
	{ NM_ITEM,  NM_BARLABEL,        0,   0, 0, NULL },
	{ NM_ITEM,  "About...",         "?", 0, 0, (APTR) ID_ABOUT },
	{ NM_ITEM,  "About MUI...",     0,   0, 0, (APTR) ID_ABOUTMUI },
	{ NM_ITEM,  NM_BARLABEL,        0,   0, 0, NULL },
	{ NM_ITEM,  "Iconify",          "I", 0, 0, (APTR) ID_ICONIFY },
	{ NM_ITEM,  "Quit",             "Q", 0, 0, (APTR) MUIV_Application_ReturnID_Quit },

	{ NM_TITLE, "Disc",             0,   0, 0, NULL },
	{ NM_ITEM,  "Load Drive :0...", "0", 0, 0, (APTR) ID_DISC0 },
	{ NM_ITEM,  "Load Drive :1...", "1", 0, 0, (APTR) ID_DISC1 },
	{ NM_ITEM,  NM_BARLABEL,        0,   0, 0, NULL },
	{ NM_ITEM,  "Create Blank Drive :0", 0, 0, 0, NULL },
	BLANK_ITEMS(ID_BLANK0),
	{ NM_ITEM,  "Create Blank Drive :1", 0, 0, 0, NULL },
	BLANK_ITEMS(ID_BLANK1),

	{ NM_END,   NULL,               0,   0, 0, NULL }
};

/* Shown by the about window. That needs a version with two numbers, and the
   copyright has to start with the real copyright sign and a space */
#define ABOUT_VERSION     "$VER: RPCEmu 0.9 (29.12.2026)"
#define ABOUT_COPYRIGHT   "\xa9 2005-2020 RPCEmu Developers"
#define ABOUT_AUTHOR      "Michael Grunditz, Stefan Blixth"
#define ABOUT_DESCRIPTION "Emulator of the Acorn Risc PC"

#define ABOUT_CREDITS \
	"\33bMorphOS version:\33n\n" \
	"\tMichael Grunditz\n" \
	"\tStefan Blixth\n\n" \
	"\33bBased on:\33n\n" \
	"\tRPCEmu " VERSION "\n" \
	"\twww.marutan.net/rpcemu\n\n" \
	"\33bLicense:\33n\n" \
	"\tGNU General Public License,\n" \
	"\tversion 2"

/* For the plain requester, if there is no Aboutbox.mcc */
#define ABOUT_TEXT \
	"\33c\33bRPCEmu for MorphOS\33n\n\n" \
	ABOUT_DESCRIPTION ", based on RPCEmu " VERSION "\n" \
	"Copyright 2005-2020 RPCEmu Developers\n\n" \
	"MorphOS version by Michael Grunditz and Stefan Blixth\n\n" \
	"Released under the terms of the\n" \
	"GNU General Public License, version 2\n\n" \
	"https://www.marutan.net/rpcemu/"

/* MUI doesn't copy the title of a window. The two buffers are used in turns, so
   that the text that is shown is never changed */
static char window_titles[2][64] = { "RPCEmu for MorphOS", "" };
static int window_title = 0;

/* Shown on the Ambient desktop while the program is iconified */
static struct DiskObject *app_icon = NULL;

/**
 * Only after the application is disposed, which uses it.
 */
static void
app_icon_free(void)
{
	if (app_icon != NULL)
	{
		FreeDiskObject(app_icon);
		app_icon = NULL;
	}
}

static volatile BOOL reset_requested = FALSE; /* Set by the menu, handled by the emulation thread */

struct Data {
	int sizex;
	int sizey;
	BOOL showpointer;
	BOOL rightbutton;	/* The right mouse button is held down for RISC OS */
};
int updatemips = 0; /**< bool of whether to update the mips speed in the program title bar */
Perf perf = {
	0.0f, /* mips */
	0.0f, /* mhz */
	0.0f, /* tlb_sec */
	0.0f, /* flush_sec */
	0,    /* mips_count */
	0.0f  /* mips_total */
};

	APTR app;
// Some code borrowed from E-UAE (Develin) =)



void Cleanup_Libs()
{
/*
	if (LayersBase)
	{
		CloseLibrary (LayersBase);
		LayersBase = NULL;
	}
*/
}

BOOL Init_Libs()
{
/*
   LayersBase = OpenLibrary ("layers.library", 0L);
	if (!LayersBase)
	{
		printf ("No layers.library\n");
		return 0;
	}
	else
	{
      return 1;
	}
*/

   return 1;
}


static struct Task *main_task;             /* The task running main() */
static struct Task *volatile video_task;   /* The task running vidcthreadrunner2() */
static struct MUI_CustomClass *mcc;
/* Bits for mouse_mouse_press() */
#define MOUSE_ADJUST	2
#define MOUSE_MENU	4

static int swap_mouse = 0;                   /* Menu on the right button, Adjust on the middle one */
static char fatal_message[512];            /* Set if the emulator stops because of an error */

/**
 * Stop both threads and wait for them, must be done before freeing anything
 * they use. The emulation thread goes first, as it is the one waking the
 * video thread.
 *
 * thread: main
 */
static void
stop_threads(void)
{
	working=FALSE;
	running1=0;
	running2=0;
	if (emu_thread_started)
	{
		pthread_join(video_thread3, NULL);
		emu_thread_started = FALSE;
	}
	if (video_thread_started)
	{
		pthread_mutex_lock(&video_mutex);
		pthread_cond_signal(&video_cond);
		pthread_mutex_unlock(&video_mutex);
		pthread_join(video_thread2, NULL);
		video_thread_started = FALSE;
	}
}

/* Key events on their way from the main task to the emulation thread. The queue
   of the emulated keyboard may only be used by the emulation thread, otherwise
   codes can get lost and leave keys stuck. key_put is only written by the main
   task and key_get only by the emulation thread, so no lock is needed. */
#define KEY_EVENTS 64
static volatile UBYTE key_events[KEY_EVENTS];
static volatile unsigned key_put = 0, key_get = 0;

/* Disc images on their way from the main task to the emulation thread */
static pthread_mutex_t disc_mutex = PTHREAD_MUTEX_INITIALIZER;
static char disc_request[2][512];
static volatile BOOL disc_requested = FALSE;

/* Pseudo key code: the window is no longer active, release all keys */
#define KEY_RELEASE_ALL 0xff

/* Keys that are down in RISC OS, only used by the emulation thread */
static UBYTE key_down[128];

/**
 * thread: main
 *
 * @param code Raw key code, with bit 7 set if the key was released
 */
static void
key_event_put(UWORD code)
{
	const unsigned next = (key_put + 1) % KEY_EVENTS;

	if (next != key_get)
	{
		key_events[key_put] = (UBYTE) code;
		key_put = next;
	}
}

/**
 * Pass the waiting key events on to the emulated keyboard.
 *
 * thread: emulation
 */
static void
key_events_process(void)
{
	while (key_get != key_put)
	{
		const UBYTE code = key_events[key_get];

		key_get = (key_get + 1) % KEY_EVENTS;
		if (code == KEY_RELEASE_ALL)
		{
			int k;

			for (k = 0; k < 128; k++)
			{
				if (key_down[k])
				{
					key_down[k] = 0;
					keyboard_key_release(keyboard_map_key(k));
				}
			}
		}
		else if (code & 0x80)
		{
			/* Ignore keys that were pressed in another window, such as the
			   Return that started the emulator from a shell */
			if (key_down[code & 0x7f])
			{
				key_down[code & 0x7f] = 0;
				keyboard_key_release(keyboard_map_key(code & 0x7f));
			}
		}
		else if (code == RAWKEY_NM_WHEEL_UP)
		{
			podulerom_mouse_wheel_change(1);
		}
		else if (code == RAWKEY_NM_WHEEL_DOWN)
		{
			podulerom_mouse_wheel_change(-1);
		}
		else
		{
			key_down[code] = 1;
			keyboard_key_press(keyboard_map_key(code));
		}
	}
}

/**
 * Put the disc images chosen in the menu into the emulated floppy drives.
 *
 * thread: emulation
 */
static void
disc_requests_process(void)
{
	static char name[512];
	int drive;

	for (drive = 0; drive < 2; drive++)
	{
		const char *reason;

		pthread_mutex_lock(&disc_mutex);
		strcpy(name, disc_request[drive]);
		disc_request[drive][0] = '\0';
		if (drive == 0)
		{
			disc_requested = FALSE; /* Both are looked at now */
		}
		pthread_mutex_unlock(&disc_mutex);

		if (name[0] == '\0')
		{
			continue;
		}
		reason = fdc_image_load(name, drive);
		if (reason != NULL)
		{
			printf("Floppy drive %d: %s: %s\n", drive, name, reason);
			DoMethod(app, MUIM_Application_PushMethod, MyObj, 3,
			         MUIM_RPCEmu_DiscError, drive, reason);
		}
	}
}

/**
 * Tell the user about the error passed to fatal(), if there was one.
 *
 * thread: main
 */
static void
show_fatal_message(void)
{
	if (fatal_message[0] != '\0')
	{
		ULONG params[1];

		params[0] = (ULONG) fatal_message;
		MUI_RequestA(app, window, 0, "RPCEmu", "*_OK", "%s", params);
	}
}

static void display_close(void);
static void window_forget(void);

/**
 * Report an error it isn't possible to continue after, and stop the emulator.
 * May be called from any of our threads. Never returns.
 */
void
fatal(const char *format, ...)
{
	va_list ap;

	va_start(ap, format);
	vsnprintf(fatal_message, sizeof(fatal_message), format, ap);
	va_end(ap);
	printf("FATAL: %s\n", fatal_message);

	if (FindTask(NULL) != main_task)
	{
		/* Let the main task do the cleaning up, and end only this thread */
		DoMethod(app, MUIM_Application_PushMethod, app, 2,
			MUIM_Application_ReturnID, MUIV_Application_ReturnID_Quit);
		if (FindTask(NULL) == video_task)
		{
			/* The video thread always holds this while drawing */
			pthread_mutex_unlock(&video_mutex);
		}
		if (FindTask(NULL) != video_task)
		{
			fdc_image_eject(0);
			fdc_image_eject(1);
			network_morphos_close();
			sound_thread_close();
		}
		pthread_exit(NULL);
	}

	stop_threads();
	show_fatal_message();
	display_close();
	window_forget();
	MUI_DisposeObject(app);
	app_icon_free();
	MUI_DeleteCustomClass(mcc);
	exit(20);
}


/***************************************************************************/
/* Window and fullscreen mode                                              */
/***************************************************************************/

/* All of this is only changed by the main task. The video thread reads
   display_ready, picture_shown and fullscreen_screen while it holds video_mutex, so the main
   task must hold it as well when it changes them. */
static BOOL display_ready = TRUE;               /* The window is open, it may be drawn in */
static BOOL picture_shown = FALSE;              /* MUI shows the picture, FALSE while iconified */
static struct Screen *fullscreen_screen = NULL; /* Our own screen, NULL in window mode */
static int picture_width = 640;                 /* Size of the current screen mode of RISC OS */
static int picture_height = 480;

/* The size the emulation thread has asked for last */
static volatile int wanted_width = 640;
static volatile int wanted_height = 480;

/* How often the window may still be corrected in this screen mode, if it doesn't
   have the right size, and how often that has failed in a row */
#define WINDOW_FIT_TRIES 10
static int window_fit_tries = WINDOW_FIT_TRIES;
static int window_fit_failed = 0;

/* A change of the window needs a moment, don't look at its size before that */
#define WINDOW_FIT_WAIT 200000 /* us */
static uint64_t window_fit_time = 0;

/* After a new screen mode the size is not only checked once a second, but also
   this often, at these intervals. Only used by the emulation thread */
#define EARLY_CHECKS 4
#define EARLY_CHECK_INTERVAL 250000 /* us */
static int early_checks = 0;
static uint64_t early_check_time;

/* The way back to window mode */
static struct Screen *window_screen = NULL;     /* The screen the window was on */
static BOOL window_screen_locked = FALSE;
static LONG window_left, window_top;
static LONG window_max_width, window_max_height; /* Largest picture that fits on that screen, 0 if not known yet */

/**
 * Where to draw the picture, in the coordinates of the window. In fullscreen
 * mode it is in the middle of the screen.
 *
 * thread: main, or any thread that holds video_mutex
 *
 * @param picture_w Size of the picture
 * @param picture_h
 * @param left      Filled in with the position of the picture
 * @param top
 * @param width     Filled in with the space there is for it
 * @param height
 * @return 0 if it is not possible to draw now
 */
int
display_get_area(int picture_w, int picture_h, int *left, int *top, int *width, int *height)
{
	if (!display_ready || !picture_shown)
	{
		return 0;
	}
	if (fullscreen_screen != NULL)
	{
		*left = (fullscreen_screen->Width - picture_w) / 2;
		*top = (fullscreen_screen->Height - picture_h) / 2;
		if (*left < 0)
		{
			*left = 0;
		}
		if (*top < 0)
		{
			*top = 0;
		}
		*width = fullscreen_screen->Width - *left;
		*height = fullscreen_screen->Height - *top;
	}
	else
	{
		*left = _mleft(MyObj);
		*top = _mtop(MyObj);
		*width = _mwidth(MyObj);
		*height = _mheight(MyObj);
	}
	return 1;
}

/**
 * Let the video thread draw in the window, or wait until it has stopped.
 */
static void
display_set_ready(BOOL ready, struct Screen *screen)
{
	pthread_mutex_lock(&video_mutex);
	display_ready = ready;
	fullscreen_screen = screen;
	pthread_mutex_unlock(&video_mutex);
}

/**
 * Open a screen for the current screen mode of RISC OS.
 *
 * @param desktop The screen of the window
 * @return NULL if there is no screen the picture fits on
 */
static struct Screen *
fullscreen_open_screen(struct Screen *desktop)
{
	ULONG modes[2];
	int i;

	modes[0] = BestCModeIDTags(CYBRBIDTG_NominalWidth, picture_width,
	                           CYBRBIDTG_NominalHeight, picture_height,
	                           CYBRBIDTG_Depth, GetCyberMapAttr(desktop->RastPort.BitMap, CYBRMATTR_DEPTH),
	                           TAG_DONE);
	modes[1] = GetVPModeID(&desktop->ViewPort); /* If there is nothing better */

	for (i = 0; i < 2; i++)
	{
		struct Screen *screen;

		if (modes[i] == (ULONG) INVALID_ID)
		{
			continue;
		}
		screen = OpenScreenTags(NULL,
		                        SA_Title,     (ULONG) "RPCEmu",
		                        SA_ShowTitle, FALSE,
		                        SA_DisplayID, modes[i],
		                        SA_Quiet,     TRUE,
		                        TAG_DONE);
		if (screen == NULL)
		{
			continue;
		}
		if (screen->Width >= picture_width && screen->Height >= picture_height)
		{
			printf("Fullscreen: %dx%d for a picture of %dx%d\n",
			       screen->Width, screen->Height, picture_width, picture_height);
			return screen;
		}
		CloseScreen(screen);
	}
	printf("Fullscreen: no screen mode for %dx%d\n", picture_width, picture_height);
	return NULL;
}

/**
 * Find out how large a picture can be in window mode.
 */
static void
window_find_max(struct Window *w)
{
	window_max_width = w->WScreen->Width - (w->Width - _mwidth(MyObj));
	window_max_height = w->WScreen->Height - (w->Height - _mheight(MyObj));
}

/**
 * Remember where the window is, and keep its screen from being closed while the
 * window is on ours.
 */
static void
window_remember(struct Window *w)
{
	struct List *list;
	struct PubScreenNode *node;
	char name[MAXPUBSCREENNAME + 1] = "";

	window_screen = w->WScreen;
	window_left = w->LeftEdge;
	window_top = w->TopEdge;
	window_find_max(w);

	list = LockPubScreenList();
	for (node = (struct PubScreenNode *) list->lh_Head; node->psn_Node.ln_Succ != NULL;
	     node = (struct PubScreenNode *) node->psn_Node.ln_Succ)
	{
		if (node->psn_Screen == window_screen && node->psn_Node.ln_Name != NULL)
		{
			strncpy(name, node->psn_Node.ln_Name, sizeof(name) - 1);
		}
	}
	UnlockPubScreenList();
	window_screen_locked = (name[0] != '\0' && LockPubScreen((STRPTR) name) != NULL);
}

/**
 * Close the window, and the screen if there is one. The video thread doesn't
 * draw any more after this.
 */
static void
display_close(void)
{
	struct Screen *screen = fullscreen_screen;

	display_set_ready(FALSE, NULL);
	set(window, MUIA_Window_Open, FALSE);
	win = NULL;
	if (screen != NULL)
	{
		/* MUI must not use the screen any more when it is closed */
		set(window, MUIA_Window_Screen, window_screen);
		CloseScreen(screen);
	}
}

/**
 * The window is on its own screen again, or the program ends.
 */
static void
window_forget(void)
{
	if (window_screen_locked)
	{
		UnlockPubScreen(NULL, window_screen);
		window_screen_locked = FALSE;
	}
}

/**
 * Open the window again, on the given screen or in window mode if that is NULL.
 *
 * @return FALSE if that isn't possible
 */
static BOOL
display_open(struct Screen *screen)
{
	const BOOL full = (screen != NULL);

	/* Not ready to be drawn in yet, but the size limits depend on the mode */
	display_set_ready(FALSE, screen);

	SetAttrs(window,
	         MUIA_Window_Screen,      full ? screen : window_screen,
	         MUIA_Window_Borderless,  full,
	         MUIA_Window_DragBar,     !full,
	         MUIA_Window_CloseGadget, !full,
	         MUIA_Window_DepthGadget, !full,
	         MUIA_Window_Title,       full ? NULL : window_titles[window_title],
	         MUIA_Window_LeftEdge,    full ? 0 : window_left,
	         MUIA_Window_TopEdge,     full ? 0 : window_top,
	         MUIA_Window_NoMenus,     full, /* The right button is for RISC OS */
	         full ? MUIA_Window_Width : TAG_IGNORE,  full ? screen->Width : 0,
	         full ? MUIA_Window_Height : TAG_IGNORE, full ? screen->Height : 0,
	         TAG_DONE);
	set(window, MUIA_Window_Open, TRUE);
	get(window, MUIA_Window_Window, &win);
	if (win == NULL)
	{
		return FALSE;
	}

	if (full)
	{
		/* MUI may have remembered another size for the window */
		if (win->LeftEdge != 0 || win->TopEdge != 0 ||
		    win->Width != screen->Width || win->Height != screen->Height)
		{
			ChangeWindowBox(win, 0, 0, screen->Width, screen->Height);
		}
		ActivateWindow(win);
	}
	else
	{
		window_forget();
	}

	display_set_ready(TRUE, screen);
	if (!full)
	{
		SetAttrs(window, MUIA_Window_LeftEdge, window_left,
		         MUIA_Window_TopEdge, window_top, TAG_DONE);
	}
	vidc_request_redraw(); /* What was drawn until now is lost */
	return TRUE;
}

/**
 * Swap between window and fullscreen mode, or fit the fullscreen mode to a new
 * screen mode of RISC OS. Goes to window mode if fullscreen isn't possible.
 *
 * thread: main
 */
static void
display_switch(BOOL full)
{
	struct Screen *screen;

	if (win == NULL)
	{
		return;
	}
	if (fullscreen_screen == NULL)
	{
		if (!full)
		{
			return;
		}
		window_remember(win);
	}

	/* The release of these goes to a window that doesn't exist any more */
	key_event_put(KEY_RELEASE_ALL);
	mouse_mouse_release(1 | MOUSE_ADJUST | MOUSE_MENU);

	screen = full ? fullscreen_open_screen(window_screen) : NULL;
	if (full && screen == NULL && fullscreen_screen == NULL)
	{
		/* Just stay in the window */
		window_forget();
		DisplayBeep(window_screen);
		return;
	}

	display_close();
	if (display_open(screen))
	{
		return;
	}
	if (screen != NULL)
	{
		fullscreen_screen = screen;
		display_close();
		if (display_open(NULL))
		{
			return;
		}
	}

	/* Nothing to see and no way to continue */
	printf("Could not open the window again.\n");
	DoMethod(app, MUIM_Application_ReturnID, MUIV_Application_ReturnID_Quit);
}

/**
 * Close the window and open it again in the same place. MUI then has to work out
 * its size from the beginning.
 *
 * thread: main
 */
static void
window_reopen(void)
{
	window_remember(win);
	key_event_put(KEY_RELEASE_ALL);
	mouse_mouse_release(1 | MOUSE_ADJUST | MOUSE_MENU);
	display_close();
	if (!display_open(NULL))
	{
		printf("Could not open the window again.\n");
		DoMethod(app, MUIM_Application_ReturnID, MUIV_Application_ReturnID_Quit);
	}
}


/***************************************************************************/
/* Here is the beginning of our new class...                               */
/***************************************************************************/

/*
** This is the instance data for our custom class.
*/


SAVEDS ULONG mNew(struct IClass *cl, Object *obj, struct opSet *msg)
{
	struct Data *data;
	obj = DoSuperNew(cl, obj,
						  InnerSpacing(0, 0),
						  MUIA_Frame,        MUIV_Frame_None,
						  MUIA_Background,   MUII_WindowBack,
						  MUIA_FillArea,     TRUE,
						  MUIA_DoubleBuffer, FALSE,
						  TAG_MORE,          msg->ops_AttrList);

	if (!obj)
		return(0);

	data = (struct Data *)INST_DATA(cl, obj);

	data->showpointer = TRUE;
	return((ULONG)obj);
}



/*
** AskMinMax method will be called before the window is opened
** and before layout takes place. We need to tell MUI the
** minimum, maximum and default size of our object.
*/

SAVEDS ULONG mAskMinMax(struct IClass *cl,Object *obj,struct MUIP_AskMinMax *msg)
{
	/*
	** let our superclass first fill in what it thinks about sizes.
	** this will e.g. add the size of frame and inner spacing.
	*/

	DoSuperMethodA(cl,obj,msg);

	/*
	** now add the values specific to our object. note that we
	** indeed need to *add* these values, not just set them!
	*/

	msg->MinMaxInfo->MinWidth  += 100;
	msg->MinMaxInfo->DefWidth  += 640;
	msg->MinMaxInfo->MaxWidth  += 4096;

	msg->MinMaxInfo->MinHeight += 40;
	msg->MinMaxInfo->DefHeight += 400; //480;
	msg->MinMaxInfo->MaxHeight += 4096;

	if (fullscreen_screen != NULL)
	{
		/* As large as the screen, whatever its size is */
		msg->MinMaxInfo->DefWidth  = MAX(msg->MinMaxInfo->DefWidth, fullscreen_screen->Width);
		msg->MinMaxInfo->DefHeight = MAX(msg->MinMaxInfo->DefHeight, fullscreen_screen->Height);
		msg->MinMaxInfo->MaxWidth  = MUI_MAXMAX;
		msg->MinMaxInfo->MaxHeight = MUI_MAXMAX;
	}
	else
	{
		/* Exactly the size of the picture. MUI remembers the last size of the
		   window, also that of the fullscreen window and from the last time
		   the emulator was used, and would open it with that otherwise.
		   The window can't be larger than its screen */
		LONG width = picture_width;
		LONG height = picture_height;

		if (window_max_width > 0 && window_max_height > 0)
		{
			width = MIN(width, window_max_width);
			height = MIN(height, window_max_height);
		}
		width = MAX(100, width);
		height = MAX(40, height);

		msg->MinMaxInfo->MinWidth  += width - 100; /* Added above */
		msg->MinMaxInfo->DefWidth   = msg->MinMaxInfo->MinWidth;
		msg->MinMaxInfo->MaxWidth   = msg->MinMaxInfo->MinWidth;
		msg->MinMaxInfo->MinHeight += height - 40;
		msg->MinMaxInfo->DefHeight  = msg->MinMaxInfo->MinHeight;
		msg->MinMaxInfo->MaxHeight  = msg->MinMaxInfo->MinHeight;
	}

	return(0);
}


/*
** Draw method is called whenever MUI feels we should render
** our object. This usually happens after layout is finished
** or when we need to refresh in a simplerefresh window.
** Note: You may only render within the rectangle
**       _mleft(obj), _mtop(obj), _mwidth(obj), _mheight(obj).
*/

SAVEDS ULONG mDraw(struct IClass *cl,Object *obj,struct MUIP_Draw *msg)
{
	struct Data *data = INST_DATA(cl,obj);

	/*
	** let our superclass draw itself first, area class would
	** e.g. draw the frame and clear the whole region. What
	** it does exactly depends on msg->flags.
	**
	** Note: You *must* call the super method prior to do
	** anything else, otherwise msg->flags will not be set
	** properly !
	*/

	DoSuperMethodA(cl,obj,msg);

	/*
	** if MADF_DRAWOBJECT isn't set, we shouldn't draw anything.
	** MUI just wanted to update the frame or something like that.
	*/

	/* The picture may be smaller than the screen, black is around it */
	if (fullscreen_screen != NULL)
	{
		FillPixelArray(_rp(obj), 0, 0, _window(obj)->Width, _window(obj)->Height, 0);
	}

	/* The background may have been drawn over the picture. Only the video
	   thread draws the picture, so ask for it instead of doing it here. */
	vidc_request_redraw();

	return(0);
}


SAVEDS ULONG mSetup(struct IClass *cl,Object *obj,Msg msg)
{
	if (!(DoSuperMethodA(cl,obj,msg)))
		return(FALSE);

	MUI_RequestIDCMP(obj,IDCMP_MOUSEBUTTONS|IDCMP_RAWKEY|IDCMP_MOUSEMOVE|IDCMP_INACTIVEWINDOW|IDCMP_ACTIVEWINDOW);

	return(TRUE);
}


/*
** MUI calls these whenever the window opens and closes, also when the program
** is iconified, and around a new layout. The video thread may only draw between
** them: mHide() waits until it has finished.
*/

static void picture_set_shown(BOOL shown)
{
	pthread_mutex_lock(&video_mutex);
	picture_shown = shown;
	pthread_mutex_unlock(&video_mutex);
}

SAVEDS ULONG mShow(struct IClass *cl,Object *obj,Msg msg)
{
	if (!(DoSuperMethodA(cl,obj,msg)))
		return(FALSE);

	win = _window(obj); /* A new one after the program was iconified */
	picture_set_shown(TRUE);
	vidc_request_redraw(); /* Nothing was drawn while it was hidden */
	return(TRUE);
}

SAVEDS ULONG mHide(struct IClass *cl,Object *obj,Msg msg)
{
	picture_set_shown(FALSE);
	win = NULL;
	return(DoSuperMethodA(cl,obj,msg));
}


SAVEDS ULONG mCleanup(struct IClass *cl,Object *obj,Msg msg)
{
	struct Data *data = INST_DATA(cl,obj);

	/* The window is going away, a new one starts with the normal pointer */
	data->showpointer = TRUE;
	data->rightbutton = FALSE;

	MUI_RejectIDCMP(obj,IDCMP_MOUSEBUTTONS|IDCMP_RAWKEY|IDCMP_MOUSEMOVE|IDCMP_INACTIVEWINDOW|IDCMP_ACTIVEWINDOW);
	return(DoSuperMethodA(cl,obj,msg));
}


/*
** Above the picture the pointer is drawn by RISC OS and the right mouse button
** is for RISC OS, everywhere else that button opens our menu.
*/

static void pointer_update(Object *obj, struct Data *data, BOOL above)
{
	struct Window *w = _window(obj);

	if (above == !data->showpointer)
	{
		return;
	}
	SetWindowPointer(w, WA_PointerType,
	                 above ? POINTERTYPE_INVISIBLE : POINTERTYPE_NORMAL, TAG_DONE);
	data->showpointer = !above;

	if (fullscreen_screen == NULL)
	{
		set(window, MUIA_Window_NoMenus, above);
	}
	Forbid();
	if (above)
	{
		w->Flags |= WFLG_RMBTRAP;
	}
	else if (fullscreen_screen == NULL)
	{
		w->Flags &= ~WFLG_RMBTRAP;
	}
	Permit();
}


SAVEDS ULONG mHandleInput(struct IClass *cl,Object *obj,struct MUIP_HandleInput *msg)
{
	#define _between(a,x,b) ((x)>=(a) && (x)<=(b))
	/* In fullscreen mode everything is for RISC OS */
	#define _isinpicture(x,y) (fullscreen_screen != NULL || _isinobject((x),(y)))
	#define _isinobject(x,y) (_between(_mleft(obj),(x),_mright(obj)) && _between(_mtop(obj),(y),_mbottom(obj)))
	struct IntuiMessage * imsg;
	struct Data *data = INST_DATA(cl,obj);

	if (msg->imsg)
	{
	imsg=msg->imsg;
		running1=1;
//			eventdone=TRUE;
			mx = imsg->IDCMPWindow->MouseX;
			my = imsg->IDCMPWindow->MouseY;
		switch (msg->imsg->Class)
		{
       case IDCMP_RAWKEY:
            {
                /* Left Alt + Return, not for RISC OS. The window can't be closed
                   while it handles a key, so this is done a moment later */
                if ((imsg->Code == RAWKEY_RETURN || imsg->Code == RAWKEY_KP_ENTER) &&
                    (imsg->Qualifier & IEQUALIFIER_LALT))
                {
                    if (!(imsg->Qualifier & IEQUALIFIER_REPEAT))
                    {
                        DoMethod(app, MUIM_Application_PushMethod, obj, 1, MUIM_RPCEmu_Fullscreen);
                    }
                    break;
                }
                /* The scroll wheel also arrives here, only the picture is for RISC OS */
                if (imsg->Code < RAWKEY_NM_WHEEL_UP || imsg->Code > RAWKEY_NM_WHEEL_RIGHT ||
                    _isinpicture(mx, my))
                {
                    key_event_put(imsg->Code);
                }
                
                break;
            }
		 case IDCMP_INACTIVEWINDOW:
			 /* The release of keys that are still down goes to another window */
			 key_event_put(KEY_RELEASE_ALL);
			 break;
		 case IDCMP_ACTIVEWINDOW:
			 /* The pointer may be somewhere else than when it was last active */
			 pointer_update(obj, data, _isinpicture(mx, my));
			 break;
		 case IDCMP_MOUSEMOVE:
		 {

			 int left, top, width, height;

			 /* Not while RISC OS has the right button, its release would get lost */
			 if (!data->rightbutton)
			 {
				 pointer_update(obj, data, _isinpicture(mx, my));
			 }

			 if (display_get_area(picture_width, picture_height, &left, &top, &width, &height))
			 {
				 mouse_mouse_move(imsg->MouseX - left, imsg->MouseY - top);
			 }
			 //printf("x: %d y: %d\n",imsg->MouseX,imsg->MouseY);
			 break;
		 }
		 case IDCMP_MOUSEBUTTONS:
			 switch (imsg->Code)
			 {
				 case SELECTDOWN:
					 /* Clicks on the frame are not for RISC OS */
					 if (_isinpicture(mx, my))
						 mouse_mouse_press(1);
					 break;
				 case SELECTUP:
					 mouse_mouse_release(1);
					 break;
				 /* As on a RISC OS mouse the middle button is Menu and the right
				    button is Adjust, unless the option swapmouse is given */
				 case MENUDOWN:
					 if (_isinpicture(mx, my))
					 {
						 data->rightbutton = TRUE;
						 mouse_mouse_press(swap_mouse ? MOUSE_MENU : MOUSE_ADJUST);
					 }
					 break;
				 case MENUUP:
					 data->rightbutton = FALSE;
					 mouse_mouse_release(swap_mouse ? MOUSE_MENU : MOUSE_ADJUST);
					 break;
				 case MIDDLEDOWN:
					 if (_isinpicture(mx, my))
						 mouse_mouse_press(swap_mouse ? MOUSE_ADJUST : MOUSE_MENU);
					 break;
				 case MIDDLEUP:
					 mouse_mouse_release(swap_mouse ? MOUSE_ADJUST : MOUSE_MENU);
					 break;
				 default:
					 break;
			 }

				 default:
					 break;
		}

		/* Don't ReplyMsg() here: the message belongs to MUI, which replies to it itself */

}
	return(DoSuperMethodA(cl,obj,msg));
}


/*
** The size the window needs for the picture. It can't be larger than its screen.
*/

static void window_wanted_size(Object *obj, struct Window *w, LONG *width, LONG *height)
{
	/* Above the picture is the title bar, but below it
	   only the object's frame and the window border */
	*width  = _mleft(obj)*2 + picture_width;
	*height = _mtop(obj) + picture_height
	        + (_bottom(obj) - _mbottom(obj)) + w->BorderBottom;

	*width  = MIN(*width, w->WScreen->Width);
	*height = MIN(*height, w->WScreen->Height);
}


/*
** Let MUI ask for the size of the picture again. It then resizes the window.
*/

static void window_layout(Object *obj)
{
	Object *parent = NULL;

	get(obj, MUIA_Parent, &parent);
	if (parent && DoMethod(parent, MUIM_Group_InitChange))
	{
		DoMethod(parent, MUIM_Group_ExitChange);
	}
}


/*
** Now and then the window doesn't get the size it was told to, or loses it again
** a moment later, mostly when the screen mode changes while RISC OS starts.
** Called once a second, and more often after a new screen mode. It never stops
** looking, as the size may be right at first.
*/

static uint64_t time_now_us(void)
{
	struct timeval now;

	GetSysTime((APTR) &now);
	return (uint64_t) now.tv_secs * 1000000 + now.tv_micro;
}

static void window_check_size(Object *obj)
{
	struct Window *w = win;
	LONG width, height, inner_width, inner_height, left, top;

	/* Also not while the program is iconified */
	if (fullscreen_screen != NULL || w == NULL)
	{
		return;
	}
	window_wanted_size(obj, w, &width, &height);
	inner_width  = width - _mleft(obj)*2;
	inner_height = height - _mtop(obj) - (_bottom(obj) - _mbottom(obj)) - w->BorderBottom;
	if (w->Width == width && w->Height == height &&
	    _mwidth(obj) == inner_width && _mheight(obj) == inner_height)
	{
		window_fit_failed = 0;
		return;
	}
	if (window_fit_tries == 0 || time_now_us() - window_fit_time < WINDOW_FIT_WAIT)
	{
		return;
	}
	window_fit_time = time_now_us();
	window_fit_tries--;
	window_fit_failed++;
	printf("Window: is %dx%d instead of %dx%d, picture %dx%d instead of %dx%d, "
	       "limits %dx%d to %dx%d, correction %d\n",
	       (int) w->Width, (int) w->Height, (int) width, (int) height,
	       (int) _mwidth(obj), (int) _mheight(obj), (int) inner_width, (int) inner_height,
	       (int) w->MinWidth, (int) w->MinHeight,
	       (int) (UWORD) w->MaxWidth, (int) (UWORD) w->MaxHeight, window_fit_failed);

	switch (window_fit_failed)
	{
		case 1:
			window_layout(obj);
			break;
		case 2:
			/* It has to fit on the screen, or nothing is changed */
			left = MAX(0, MIN(w->LeftEdge, w->WScreen->Width - width));
			top  = MAX(0, MIN(w->TopEdge, w->WScreen->Height - height));
			ChangeWindowBox(w, left, top, width, height);
			break;
		case 3:
			window_reopen();
			break;
		default:
			window_fit_tries = 0; /* Nothing helps, wait for the next screen mode */
			break;
	}
	vidc_request_redraw();
}


/*
** Fit the window to a new screen mode. Always runs in the main task, see
** vidc_request_resize().
*/

SAVEDS ULONG mResize(struct IClass *cl,Object *obj,Msg msg)
{
	const int new_width = wanted_width;
	const int new_height = wanted_height;

	if (fullscreen_screen != NULL && new_width == picture_width && new_height == picture_height)
	{
		return(0); /* The screen already has this size */
	}
	if (fullscreen_screen != NULL && win == NULL)
	{
		return(0); /* Hidden, mMips() tries again when it is back */
	}
	picture_width = new_width;
	picture_height = new_height;
	if (fullscreen_screen != NULL)
	{
		display_switch(TRUE); /* To a screen of the new size */
		return(0);
	}
	window_fit_tries = WINDOW_FIT_TRIES;
	window_fit_failed = 0;
	window_fit_time = time_now_us();
	window_layout(obj);
	return(0);
}


/*
** Show the MIPS value the emulation thread has measured, and the average since
** the start, in the title bar.
*/

SAVEDS ULONG mMips(struct IClass *cl,Object *obj,Msg msg)
{
	static double total = 0.0;
	static ULONG count = 0;
	const double now = mips;
	const int next = !window_title;

	total += now;
	count++;
	snprintf(window_titles[next], sizeof(window_titles[next]),
	         "RPCEmu - MIPS: %.1f AVG: %.1f", now, total / count);
	window_title = next;
	if (fullscreen_screen == NULL)
	{
		set(window, MUIA_Window_Title, window_titles[next]);
	}

	if (wanted_width != picture_width || wanted_height != picture_height)
	{
		mResize(cl, obj, msg); /* The request got lost */
	}
	else
	{
		window_check_size(obj);
	}
	return(0);
}


/*
** A disc image couldn't be loaded. Always runs in the main task.
*/

SAVEDS ULONG mDiscError(struct IClass *cl,Object *obj,struct MUIP_RPCEmu_DiscError *msg)
{
	ULONG params[2];

	params[0] = msg->drive;
	params[1] = (ULONG) msg->reason;
	MUI_RequestA(app, window, 0, "RPCEmu", "*_OK",
	             "\33cThe disc image for drive :%ld can't be used.\n\n%s", params);
	return(0);
}


/*
** Ask for the name of a disc image, to load it or to create a new one.
*/

static struct FileRequester *disc_requester = NULL; /* Kept, it remembers the drawer */

static BOOL disc_ask_name(const char *title, BOOL save, const char *initial, char *name, ULONG size)
{
	if (disc_requester == NULL)
	{
		disc_requester = (struct FileRequester *) MUI_AllocAslRequestTags(ASL_FileRequest,
			ASLFR_InitialPattern, (ULONG) "#?.(adf|adl|img|hfe)",
			ASLFR_DoPatterns,     TRUE,
			ASLFR_RejectIcons,    TRUE,
			TAG_DONE);
	}
	if (disc_requester == NULL ||
	    !MUI_AslRequestTags(disc_requester,
	                        ASLFR_Window,      (ULONG) win,
	                        ASLFR_TitleText,   (ULONG) title,
	                        ASLFR_DoSaveMode,  save,
	                        ASLFR_InitialFile, (ULONG) initial,
	                        TAG_DONE) ||
	    disc_requester->fr_File == NULL || disc_requester->fr_File[0] == '\0')
	{
		return FALSE;
	}

	name[0] = '\0';
	if (disc_requester->fr_Drawer != NULL)
	{
		strncpy(name, (const char *) disc_requester->fr_Drawer, size - 1);
		name[size - 1] = '\0';
	}
	if (!AddPart((STRPTR) name, disc_requester->fr_File, size))
	{
		DisplayBeep(NULL);
		return FALSE;
	}
	return TRUE;
}


/*
** Ask the emulation thread to put a disc image into one of the floppy drives.
*/

static void disc_insert(int drive, const char *name)
{
	pthread_mutex_lock(&disc_mutex);
	strcpy(disc_request[drive], name);
	disc_requested = TRUE;
	pthread_mutex_unlock(&disc_mutex);
}


/*
** Let the user choose a disc image for one of the floppy drives.
*/

static void disc_choose(int drive)
{
	char name[sizeof(disc_request[0])];

	if (disc_ask_name(drive ? "Load disc image, drive :1" : "Load disc image, drive :0",
	                  FALSE, "", name, sizeof(name)))
	{
		disc_insert(drive, name);
	}
}


/*
** Create a blank disc image, and put it into one of the floppy drives.
*/

static void disc_create(int drive, int type)
{
	const char *extension = disc_blank_extension(type);
	char name[sizeof(disc_request[0])];
	char initial[16];
	size_t length;
	ULONG params[1];
	BPTR lock;

	snprintf(initial, sizeof(initial), "Blank%s", extension);
	if (!disc_ask_name(drive ? "Create blank disc image, drive :1" : "Create blank disc image, drive :0",
	                   TRUE, initial, name, sizeof(name)))
	{
		return;
	}

	/* The type of an image is recognised by its extension */
	length = strlen(name);
	if (length < strlen(extension) || strcasecmp(name + length - strlen(extension), extension) != 0)
	{
		if (length + strlen(extension) >= sizeof(name))
		{
			DisplayBeep(NULL);
			return;
		}
		strcat(name, extension);
	}

	params[0] = (ULONG) FilePart((STRPTR) name);
	lock = Lock((STRPTR) name, ACCESS_READ);
	if (lock)
	{
		UnLock(lock);
		if (MUI_RequestA(app, window, 0, "RPCEmu", "_Replace|*_Cancel",
		                 "\33c%s\n\nThis file is there already. Everything on it will be lost.",
		                 params) != 1)
		{
			return;
		}
	}
	if (!disc_blank_create(name, type))
	{
		MUI_RequestA(app, window, 0, "RPCEmu", "*_OK",
		             "\33c%s\n\nThe disc image can't be created. If it is in a drive, choose another name.",
		             params);
		return;
	}
	disc_insert(drive, name);
}


/*
** Open the about window. It is created the first time it is needed, and is
** disposed together with the application. It shows the icon of the program.
*/

static void about_open(void)
{
	static Object *aboutbox = NULL;
	ULONG open = FALSE;

	if (aboutbox == NULL)
	{
		aboutbox = AboutboxObject,
			MUIA_Aboutbox_Credits, ABOUT_CREDITS,
			End;
		if (aboutbox != NULL)
		{
			DoMethod(aboutbox, MUIM_Notify, MUIA_Window_CloseRequest, TRUE,
			         MUIV_Notify_Self, 3, MUIM_Set, MUIA_Window_Open, FALSE);
			DoMethod(app, OM_ADDMEMBER, aboutbox);
		}
	}
	if (aboutbox != NULL)
	{
		set(aboutbox, MUIA_Window_Open, TRUE);
		get(aboutbox, MUIA_Window_Open, &open);
	}
	if (!open)
	{
		ULONG params[1];

		params[0] = (ULONG) ABOUT_TEXT;
		MUI_RequestA(app, window, 0, "About RPCEmu", "*_OK", "%s", params);
	}
}


/*
** Something was chosen in the menu.
*/

static void menu_handle(ULONG id)
{
	/* A window is opened, the release of keys may go to that one */
	key_event_put(KEY_RELEASE_ALL);
	mouse_mouse_release(1 | MOUSE_ADJUST | MOUSE_MENU);

	if (id >= ID_BLANK0 && id < ID_BLANK_END)
	{
		disc_create((id - ID_BLANK0) / DISC_BLANK_TYPES, (id - ID_BLANK0) % DISC_BLANK_TYPES);
		return;
	}

	switch (id)
	{
		case ID_RESET:
			/* Cancel is the default, and gives 0 */
			if (MUI_RequestA(app, window, 0, "RPCEmu", "_OK|*_Cancel",
			                 "\33cThis will reset RPCEmu!\n\nOkay to continue?", NULL) == 1)
			{
				reset_requested = TRUE;
			}
			break;
		case ID_ABOUT:
			about_open();
			break;
		case ID_ABOUTMUI:
			DoMethod(app, MUIM_Application_AboutMUI, window);
			break;
		case ID_ICONIFY:
			set(app, MUIA_Application_Iconified, TRUE);
			break;
		case ID_DISC0:
			disc_choose(0);
			break;
		case ID_DISC1:
			disc_choose(1);
			break;
	}
}


/*
** Here comes the dispatcher for our custom class. 
** Unknown/unused methods are passed to the superclass immediately.
*/

DISPATCHER(MyClass)
{
	switch (msg->MethodID)
	{
		case OM_NEW          : return(mNew        (cl,obj,(APTR)msg));
		case MUIM_AskMinMax  : return(mAskMinMax  (cl,obj,(APTR)msg));
		case MUIM_Draw       : return(mDraw       (cl,obj,(APTR)msg));
		case MUIM_HandleInput: return(mHandleInput(cl,obj,(APTR)msg));
		case MUIM_Setup      : return(mSetup      (cl,obj,(APTR)msg));
		case MUIM_Cleanup    : return(mCleanup    (cl,obj,(APTR)msg));
		case MUIM_Show       : return(mShow       (cl,obj,(APTR)msg));
		case MUIM_Hide       : return(mHide       (cl,obj,(APTR)msg));
		case MUIM_RPCEmu_Resize: return(mResize   (cl,obj,(APTR)msg));
		case MUIM_RPCEmu_Mips  : return(mMips     (cl,obj,(APTR)msg));
		case MUIM_RPCEmu_CheckSize: window_check_size(obj); return(0);
		case MUIM_RPCEmu_DiscError: return(mDiscError(cl,obj,(APTR)msg));
		case MUIM_RPCEmu_Fullscreen: display_switch(fullscreen_screen == NULL); return(0);
	}

	return(DoSuperMethodA(cl,obj,msg));
}
DISPATCHER_END


/* The window for the printouts if started from an icon, used by the startup code
   of the C library. AUTO: it only opens when there is something to print */
char __stdiowin[] = "CON:10/10/640/200/RPCEmu/AUTO";

/* Only used if started from an icon */
static struct DiskObject *program_icon = NULL;
static BPTR icon_directory = 0;
static BPTR icon_old_directory = 0;

/**
 * The program was started from an icon: get its tooltypes, and look for the
 * other files in the directory of the program.
 */
static void
icon_start(const struct WBStartup *startup)
{
	if (startup == NULL || startup->sm_NumArgs < 1 ||
	    startup->sm_ArgList[0].wa_Lock == 0)
	{
		return;
	}
	icon_directory = DupLock(startup->sm_ArgList[0].wa_Lock);
	if (icon_directory == 0) {
		return;
	}
	icon_old_directory = CurrentDir(icon_directory);
	program_icon = GetDiskObject((STRPTR) startup->sm_ArgList[0].wa_Name);
}

/**
 * All options have been looked at, the icon isn't needed any more.
 */
static void
icon_free(void)
{
	if (program_icon != NULL) {
		FreeDiskObject(program_icon);
		program_icon = NULL;
	}
}

/**
 * Go back to the original directory, called when the program ends.
 */
static void
icon_end(void)
{
	if (icon_directory != 0) {
		CurrentDir(icon_old_directory);
		UnLock(icon_directory);
		icon_directory = 0;
	}
}

/**
 * Is an option given, on the command line or as a tooltype of the icon? Case is
 * ignored, and so are leading dashes on the command line.
 */
static int
has_option(int argc, char **argv, const char *name)
{
	int c;

	if (program_icon != NULL &&
	    FindToolType((CONST STRPTR *) program_icon->do_ToolTypes, (STRPTR) name) != NULL)
	{
		return 1;
	}

	/* argc is 0 if started from an icon, argv isn't a list of strings then */
	for (c = 1; c < argc; c++) {
		const char *arg = argv[c];

		while (*arg == '-') {
			arg++;
		}
		if (strcasecmp(arg, name) == 0) {
			return 1;
		}
	}
	return 0;
}

/**
 * Make the screen modes of MorphOS available in RISC OS, as a monitor type.
 */
static void
write_monitor_file(void)
{
	static MonitorSizes sizes;
	struct List *modes;
	int ok;

	/* All with more than 256 colours, the others are of no use for our screen */
	modes = AllocCModeListTags(CYBRMREQ_MinDepth, 15,
	                           CYBRMREQ_MinWidth, 640,
	                           CYBRMREQ_MinHeight, 400,
	                           CYBRMREQ_MaxWidth, 4096,
	                           CYBRMREQ_MaxHeight, 4096,
	                           TAG_DONE);
	if (modes != NULL)
	{
		struct CyberModeNode *mode;

		for (mode = (struct CyberModeNode *) modes->lh_Head; mode->Node.ln_Succ != NULL;
		     mode = (struct CyberModeNode *) mode->Node.ln_Succ)
		{
			monitor_file_add(&sizes, mode->Width, mode->Height);
		}
		FreeCModeList(modes);
	}
	/* The screen of the window may have another size */
	monitor_file_add(&sizes, win->WScreen->Width, win->WScreen->Height);

	ok = monitor_file_write(&sizes);
	printf("Monitor type MorphOS-built-in: %d screen sizes%s\n", sizes.count,
	       ok ? "" : ", not written (no !Boot with monitor types in hostfs?)");
}

int main(int argc, char **argv)
{
	clock_t start;
    clock_t endclock;
		long timercount;
#ifdef DEVICES_TIMER_H_TIMEVAL_CAMELCASE
	 struct TimeVal currentval,currentval2;
#else
	 struct timeval currentval,currentval2;
#endif

	 ULONG extracpu=0;
    working=TRUE;
	struct Task * task1;
	struct Task * task2;
	struct timerequest tr3;
	//tr=&tr3;
	tr=NULL;
	ULONG cycles=0;
	stop1=0;
	stop2=0;
	int drawscrc=6;
	int videodelay=0;
	uint64_t t1=0,t2=0,t5=0,t6=0,normalcpu=0;
	volatile uint64_t iomdnext=(uint64_t)2000000;
	volatile uint64_t globaltime=(uint64_t)0;
	BOOL eventdone=FALSE;
	BOOL start_fullscreen=FALSE;

	winw=640;
	winh=480;

	//APTR app,window;
	main_task = FindTask(NULL);

	if (argc == 0) {
		icon_start((const struct WBStartup *) argv);
		atexit(icon_end);
	}

	/* No printouts. Must be done before the first one. Errors that stop the
	   emulator are still shown, see show_fatal_message() */
	if (has_option(argc, argv, "quiet")) {
		freopen("NIL:", "w", stdout);
		freopen("NIL:", "w", stderr);
	}

	//init();

	/* Create the new custom class with a call to MUI_CreateCustomClass(). */
	/* Caution: This function returns not a struct IClass, but a           */
	/* struct MUI_CustomClass which contains a struct IClass to be         */
	/* used with NewObject() calls.                                        */
	/* Note well: MUI creates the dispatcher hook for you, you may         */
	/* *not* use its h_Data field! If you need custom data, use the        */
	/* cl_UserData of the IClass structure!                                */

	if (!(mcc = MUI_CreateCustomClass(NULL,MUIC_Area,NULL,sizeof(struct Data),DISPATCHER_REF(MyClass))))
		printf("Could not create custom class.\n");

	/* Without it MUI uses its default icon */
	app_icon = GetDiskObject((STRPTR) "PROGDIR:RPCEmu");

	app = ApplicationObject,
		MUIA_Application_Title      , "RPCEmu",
		MUIA_Application_Version    , ABOUT_VERSION,
		MUIA_Application_Copyright  , ABOUT_COPYRIGHT,
		MUIA_Application_Author     , ABOUT_AUTHOR,
		MUIA_Application_Description, ABOUT_DESCRIPTION,
		MUIA_Application_Base       , "RPCEMU",
		MUIA_Application_DiskObject , app_icon,

		SubWindow, window = WindowObject,
			MUIA_Window_Title, window_titles[0],
			MUIA_Window_Menustrip, MUI_MakeObject(MUIO_MenustripNM, (ULONG) menu, 0),
			MUIA_Window_ID   , MAKE_ID('R','P','C','E'),
			MUIA_Window_Borderless,     FALSE,
			MUIA_Window_CloseGadget,    TRUE,
			MUIA_Window_DepthGadget,    TRUE,
			MUIA_Window_SizeGadget,     FALSE,
			MUIA_Window_DragBar,        TRUE,
			/* Escape is for RISC OS, it must not close the window */
			MUIA_Window_DisableKeys,    1 << MUIKEY_WINDOW_CLOSE,

			WindowContents, VGroup,
			   MUIA_InnerLeft,   0,
			   MUIA_InnerRight,  0,
			   MUIA_InnerTop,    0,
			   MUIA_InnerBottom, 0,
				
					Child, MyObj = NewObject(mcc->mcc_Class,NULL, TextFrame,
													 MUIA_InnerLeft, 0, MUIA_InnerRight, 0, MUIA_InnerTop, 0, MUIA_InnerBottom, 0,
					       	   				 MUIA_Background, MUII_WindowBack, TAG_DONE),

				End,
				//End,
				//Child, VSpace(2),
				//Child, HGroup,
				//MUIA_Weight,0,
				
				
				End,

			
		End;


	if (!app)
	{
		printf("Could not create application.\n");
		app_icon_free();
		if (mcc)
			MUI_DeleteCustomClass(mcc);
		return(20);
	}

	DoMethod(window,MUIM_Notify,MUIA_Window_CloseRequest,TRUE,
		app,2,MUIM_Application_ReturnID,MUIV_Application_ReturnID_Quit);
	set(window,MUIA_Window_Open,TRUE);
   if (Init_Libs())
	{
	int oldcputime=0;
	get(window,MUIA_Window_Window,&win);
	if (!win)
	{
		printf("Could not open window.\n");
		MUI_DisposeObject(app);
		app_icon_free();
		MUI_DeleteCustomClass(mcc);
		return(20);
	}
    /*win = OpenWindowTags(NULL,
						 WA_InnerWidth, winw, WA_InnerHeight, winh, WA_AutoAdjust, TRUE, WA_Title, "RPCEmu for MorphOS", WA_CloseGadget,TRUE,
                         WA_DepthGadget,TRUE,WA_DragBar,TRUE,WA_IDCMP,IDCMP_CLOSEWINDOW|IDCMP_REFRESHWINDOW|IDCMP_RAWKEY|IDCMP_MOUSEMOVE|IDCMP_MOUSEBUTTONS,
                         WA_SimpleRefresh,FALSE,WA_Activate,TRUE,WA_Flags, WFLG_REPORTMOUSE,TAG_DONE);

	*/
	window_find_max(win);
    winport=win->UserPort;
	float ggg =(800.0*600.0)/(640.0*480.0);
	running1=1;
	
    //init_pointer ();
    fdc_init();
    initvideo();

    

    cp15_init();
    
    /* Before the memory is allocated, and before the ROM is adapted to it */
    if (has_option(argc, argv, "vram16")) {
        mem_vram_size = 16;
    }
    mem_init();
    
    loadroms();
    
    arm_init();
    /* Let the host rest when RISC OS has nothing to do */
    swap_mouse = has_option(argc, argv, "swapmouse");
    start_fullscreen = has_option(argc, argv, "fullscreen");
    config.cpu_idle = !has_option(argc, argv, "noidle");
    printf("Idle sleep: %s\n", config.cpu_idle ? "on (start with \"noidle\" to switch it off)" : "off");
    if (has_option(argc, argv, "nojit")) {
        printf("Recompiler: off\n");
    } else if (jit_init()) {
        printf("Recompiler: on (start with \"nojit\" to switch it off)\n");
        jit_stats = has_option(argc, argv, "jitstats");
    } else {
        printf("Recompiler: off, not enough memory\n");
    }
    icon_free();
    cmos_init();
 
    resetarm(CPUModel_SA110); 

    keyboard_reset();
    
    initcodeblocks();
    initpodulerom();
    write_monitor_file();
   
    mem_reset(256, mem_vram_size);
    
    iomd_reset(IOMDType_IOMD);
   
    cmos_reset();
    cp15_reset(CPUModel_SA110);//SA110);//machine.cpu_model);
   
    reseti2c(I2C_PCF8583);
    resetide();
    
    superio_reset(SuperIOType_FDC37C665GT);
    
    i8042_reset();
   
    cmos_reset();
    
    podules_reset();
    
    podulerom_reset();
    if (config.network_type != NetworkType_Off) {
	network_init();
    }
    
    hostfs_reset();
	
// must be called after podules_reset()


	    
	

	
	
	currentval2=time_delay(&currentval,0);
		//start = (clock()*1000);// / CLOCKS_PER_SEC) / 1000;
		//DateStamp(&dstamp);
		t1=currentval2.tv_micro;	
		execarm(20000);
		drawscr(1);
		running2=1;
		currentval2=time_delay(&currentval,0);
		//start = (clock()*1000);// / CLOCKS_PER_SEC) / 1000;
		//DateStamp(&dstamp);
		t2=currentval2.tv_micro;
	normalcpu=t2-t1;

	/* Start the emulation thread only now: from here on it is the only one
	   allowed to call execarm() and the device callbacks */
	if (pthread_create(&video_thread3, NULL, emulation_thread, NULL) == 0)
	{
		emu_thread_started = TRUE;
	}
	else
	{
		printf("Couldn't create emulation thread\n");
	}

	/* The window has to be open already, its place is needed for the way back */
	if (start_fullscreen)
	{
		display_switch(TRUE);
	}

	//iomdnext=0;	
	
	//struct timespec start3, end3;
	
    globaltime=0x0;
	
	while(working) 
	{
		
        struct IntuiMessage *imsg;
	{
		ULONG sigs = 0;
		ULONG id;

		while ((id = DoMethod(app, MUIM_Application_NewInput, &sigs)) != (ULONG) MUIV_Application_ReturnID_Quit)
		{
			if (id != 0)
			{
				menu_handle(id);
				continue;
			}
			if (sigs)
			{
				sigs = Wait(sigs | SIGBREAKF_CTRL_C);
				if (sigs & SIGBREAKF_CTRL_C) break;
			}
		}
	working=FALSE;
	}	

		t2=currentval2.tv_micro;
		
		extracpu=t2-t1;
		
		
		globaltime+=normalcpu*10;//(uint64_t)(end3.tv_nsec-start3.tv_nsec); //(end1-t1);
		



    }
		
	stop_threads();
	show_fatal_message();

		 iomd_end();
        	free(vram);
        	free(ram00);
        	free(ram01);
        	free(rom);
        	savecmos();
        	//config_save(&config);
			//free_pointer ();
    		
		//CloseWindow(win);
	display_close();
	window_forget();
	if (disc_requester != NULL)
	{
		MUI_FreeAslRequest(disc_requester);
	}
	MUI_DisposeObject(app);     /* dispose all objects. */
	app_icon_free();
	MUI_DeleteCustomClass(mcc); /* delete the custom class. */
	   closevideo();
	
		Cleanup_Libs();
	}
		return(fatal_message[0] ? 20 : 0);
    

}

/**
 * Microseconds between two GetSysTime() results.
 *
 * The casts matter: depending on the SDK the fields are signed or unsigned.
 *
 * @return Elapsed time, 0 if the host clock was set back, and at most one
 *         second, so a clock change can't cause a flood of timer interrupts
 */
#ifdef DEVICES_TIMER_H_TIMEVAL_CAMELCASE
static uint64_t elapsed_us(const struct TimeVal *from, const struct TimeVal *to)
#else
static uint64_t elapsed_us(const struct timeval *from, const struct timeval *to)
#endif
{
	int64_t us = ((int64_t) to->tv_secs - (int64_t) from->tv_secs) * 1000000
	           + ((int64_t) to->tv_micro - (int64_t) from->tv_micro);

	if (us < 0)
	{
		return 0;
	}
	return (us > 1000000) ? 1000000 : (uint64_t) us;
}

/**
 * The time for the timers of the emulated machine.
 *
 * It never goes back, also not when the clock of the host is changed.
 *
 * thread: emulation
 *
 * @return Nanoseconds since the first call
 */
uint64_t
rpcemu_nsec_timer_ticks(void)
{
#ifdef DEVICES_TIMER_H_TIMEVAL_CAMELCASE
	static struct TimeVal last;
	struct TimeVal now;
#else
	static struct timeval last;
	struct timeval now;
#endif
	static uint64_t total = 0;
	static BOOL started = FALSE;

	GetSysTime(&now);
	if (started)
	{
		total += elapsed_us(&last, &now);
	}
	started = TRUE;
	last = now;

	return total * 1000;
}

/* When the time was last added to delaytime, see vidcthreadrunner3() */
#ifdef DEVICES_TIMER_H_TIMEVAL_CAMELCASE
static struct TimeVal lastval;
#else
static struct timeval lastval;
#endif
static struct timerequest *idle_timer = NULL; /* Belongs to the emulation thread */
static BOOL idle_waited = FALSE;              /* The timers have to be looked at now */
static struct {
	uint32_t	requests;	/* By RISC OS, since the last printout */
	uint64_t	time;		/* Microseconds spent waiting, since the last printout */
} idle_stats;

/**
 * RISC OS has nothing to do until the next interrupt (SWI Portable_Idle), so
 * let the host have the processor until it is time for the next timer tick.
 *
 * It is fine to return before there is an interrupt, RISC OS then calls this
 * again. Therefore this never waits when anything else is about to happen.
 *
 * thread: emulation
 */
void
rpcemu_idle(void)
{
#ifdef DEVICES_TIMER_H_TIMEVAL_CAMELCASE
	struct TimeVal now, end;
#else
	struct timeval now, end;
#endif
	uint64_t next;

	idle_stats.requests++;

	/* The callbacks are counted down by the main loop, which has to run for that */
	if (idle_timer == NULL || idle_waited || armirq || reset_requested || !running1 ||
	    kcallback || mcallback || fdccallback || motoron || idecallback || key_get != key_put)
	{
		return;
	}

	/* Leave the inner loop of vidcthreadrunner3() */
	idle_waited = TRUE;

	GetSysTime(&now);
	next = delaytime + elapsed_us(&lastval, &now);
	if (next >= iomdtimer)
	{
		return;
	}
	next = iomdtimer - next; /* At most 2 ms */

	idle_timer->tr_node.io_Command = TR_ADDREQUEST;
	idle_timer->tr_time.tv_secs = 0;
	idle_timer->tr_time.tv_micro = (ULONG) next;
	DoIO((struct IORequest *) idle_timer);

	if (jit_stats)
	{
		GetSysTime(&end);
		idle_stats.time += elapsed_us(&now, &end);
	}
}

/**
 * Reset the emulated machine, in the same way as at startup.
 *
 * thread: emulation
 */
static void
machine_reset(void)
{
	/* mem_reset() reallocates the RAM, which the video thread reads from */
	pthread_mutex_lock(&video_mutex);

	mem_reset(256, mem_vram_size);
	cp15_reset(CPUModel_SA110);
	resetarm(CPUModel_SA110);
	keyboard_reset();
	memset(key_down, 0, sizeof(key_down));
	disc_stop(0);
	disc_stop(1);
	fdc_reset();
	iomd_reset(IOMDType_IOMD);
	updateirqs(); /* Don't let an old interrupt hit the freshly reset CPU */
	reseti2c(I2C_PCF8583);
	resetide();
	superio_reset(SuperIOType_FDC37C665GT);
	i8042_reset();
	cmos_reset();
	podules_reset();
	podulerom_reset(); /* must be called after podules_reset() */
	network_reset();
	if (config.network_type != NetworkType_Off) {
		network_init();
	}
	hostfs_reset();

	pthread_mutex_unlock(&video_mutex);
}

/* Where the time goes, for the option jitstats. All in microseconds */
static struct {
	uint64_t total, arm, draw, timers;
	uint64_t cpu[3];		/* CPU time of the tasks when last printed */
	double	 minstructions;
} time_stats;

static uint64_t
task_cpu_time(struct Task *task)
{
	uint64_t t = 0;

	if (task != NULL) {
		NewGetTaskAttrs(task, &t, sizeof(t), TASKINFOTYPE_CPUTIME, TAG_DONE);
	}
	return t;
}

/**
 * Print where the time went, about every 10 seconds.
 *
 * thread: emulation
 */
static void
time_stats_print(void)
{
	struct Task *tasks[3];
	uint64_t now, cpu[3], sum = 0;
	double total = (double) time_stats.total;
	static int first = 1;
	int c;

	if (time_stats.total < 10000000) {
		return;
	}
	if (first) {
		ULONG version = 0, revision = 0, l2 = 0;
		UQUAD clock = 0, bus = 0;
		char machine[64] = "";

		first = 0;
		NewGetSystemAttrs(machine, sizeof(machine), SYSTEMINFOTYPE_MACHINE, TAG_DONE);
		machine[sizeof(machine) - 1] = '\0';
		NewGetSystemAttrs(&version, sizeof(version), SYSTEMINFOTYPE_PPC_CPUVERSION, TAG_DONE);
		NewGetSystemAttrs(&revision, sizeof(revision), SYSTEMINFOTYPE_PPC_CPUREVISION, TAG_DONE);
		NewGetSystemAttrs(&clock, sizeof(clock), SYSTEMINFOTYPE_PPC_CPUCLOCK, TAG_DONE);
		NewGetSystemAttrs(&bus, sizeof(bus), SYSTEMINFOTYPE_PPC_BUSCLOCK, TAG_DONE);
		NewGetSystemAttrs(&l2, sizeof(l2), SYSTEMINFOTYPE_PPC_DCACHEL2SIZE, TAG_DONE);
		printf("TIME: machine %s, CPU version %lx revision %lx, %.0f MHz, bus %.0f MHz, L2 cache %lu KB\n",
		       machine, (unsigned long) version, (unsigned long) revision,
		       (double) clock / 1e6, (double) bus / 1e6, (unsigned long) l2 / 1024);
	}

	tasks[0] = FindTask(NULL);
	tasks[1] = video_task;
	tasks[2] = main_task;
	for (c = 0; c < 3; c++) {
		now = task_cpu_time(tasks[c]);
		cpu[c] = now - time_stats.cpu[c];
		time_stats.cpu[c] = now;
		sum += cpu[c];
	}
	printf("TIME: %.1f s, %.1f MIPS; emulation thread: ARM %.1f%%, drawscr %.1f%%, timers and network %.1f%%\n",
	       total / 1e6, time_stats.minstructions / (total / 1e6),
	       ((double) time_stats.arm - time_stats.timers - idle_stats.time) * 100.0 / total, time_stats.draw * 100.0 / total,
	       time_stats.timers * 100.0 / total);
	if (sum != 0) {
		printf("TIME: CPU time: emulation %.1f%%, drawing %.1f%%, window %.1f%% of %.0f units\n",
		       cpu[0] * 100.0 / sum, cpu[1] * 100.0 / sum, cpu[2] * 100.0 / sum,
		       (double) sum);
	}
	{
		static HostFSStatistics last;

		printf("TIME: HostFS: %lu requests took %.1f%%, %lu directories read, %lu objects looked up\n",
		       (unsigned long) (hostfs_statistics.calls - last.calls),
		       hostfs_statistics.time * 100.0 / total,
		       (unsigned long) (hostfs_statistics.directories - last.directories),
		       (unsigned long) (hostfs_statistics.lookups - last.lookups));
		if (hostfs_statistics.calls != last.calls) {
			static const char *const names[8] = {
				"open", "read", "write", "args", "close", "file", "func", "gbpb"
			};

			printf("TIME: HostFS:");
			for (c = 0; c < 8; c++) {
				if (hostfs_statistics.type[c].calls != 0) {
					printf(" %s %lu (%.1f%%)", names[c],
					       (unsigned long) hostfs_statistics.type[c].calls,
					       hostfs_statistics.type[c].time * 100.0 / total);
				}
			}
			printf("\n");
		}
		memset(hostfs_statistics.type, 0, sizeof(hostfs_statistics.type));
		hostfs_statistics.time = 0;
		last = hostfs_statistics;
	}
	printf("TIME: Idle: %lu requests, waited %.1f%%\n",
	       (unsigned long) idle_stats.requests, idle_stats.time * 100.0 / total);
	idle_stats.requests = 0;
	idle_stats.time = 0;
	fflush(stdout);
	time_stats.total = time_stats.arm = time_stats.draw = time_stats.timers = 0;
	time_stats.minstructions = 0;
}

static void *
vidcthreadrunner3(void *threadid)
{
	uint64_t elapsed;

	struct timespec tv2,start8, end8,start4,end4;
	uint64_t totsecs=0;
	uint64_t instruction_count=0;
	//uint64_t videodelay=0;
	//uint64_t iomdtimer=2000;
#ifdef DEVICES_TIMER_H_TIMEVAL_CAMELCASE
	struct TimeVal currentval,armval,drawval;
#else
	struct timeval currentval,armval,drawval;
#endif
	
	iomdtimer=2000;
//	tv2.tv_nsec=400000;
	//tv2.tv_sec=0;
	delaytime=0;
	GetSysTime(&lastval);
    while (working && running1!=0)
    {
		int exec_count=0;
		
		if (!running1)
		{
			return NULL;
		}
		
		//for ( exec_count=0;exec_count<=20000;exec_count+=200)
		//{
		//GetSysTime(&currentval2);
			if (reset_requested)
			{
				reset_requested = FALSE;
				machine_reset();
			}
			if (disc_requested)
			{
				disc_requests_process();
			}
			key_events_process();
			/* Reading the clock and drawscr() below cost time as well, so
			   don't do that too often. This is about 0.1 ms, with and without
			   the recompiler. */
			idle_waited = FALSE;
			for (exec_count = 0; exec_count < (jit_enabled ? 16 : 4) && !idle_waited; exec_count++)
			{
			execarm(800);
			
			//drawscr(drawscre);
#if 1
			if (kcallback) {
			kcallback--;
			if (kcallback <= 0) {
				kcallback = 0;
				keyboard_callback_rpcemu();
			}
		}

		if (mcallback) {
			mcallback -= 10;
			if (mcallback <= 0) {
				mcallback = 0;
				mouse_ps2_callback();
			}
		}
		/* The floppy drive is only handled in arm.c. If it was done here as
		   well, a sector could end before RISC OS has fetched its last byte */
		if (idecallback) {
			idecallback -= 10;
			if (idecallback <= 0) {
				idecallback = 0;
				callbackide();
			}
		}
	
#endif
			}

	/* Call this on every pass, not only when a redraw is due: it is also what
	   passes on the vsync interrupt once the video thread has finished a frame */
	if (jit_stats) {
		GetSysTime(&armval);
	}
	drawscr(drawscre > 0);
	if (jit_stats) {
		GetSysTime(&drawval);
	}
	if (drawscre > 0) {
		drawscre--;
		if (drawscre > 5) {
			drawscre = 0;
		}
}


		
		//}	
	//drawscr(1);		
		
		if (!running1)
		{
			return NULL;
		}
		/* Time since the previous pass, so that nothing is left out */
		GetSysTime(&currentval);
		elapsed = elapsed_us(&lastval, &currentval);
		if (jit_stats) {
			/* The timers of the previous pass are included in arm,
			   and subtracted when they are known */
			time_stats.total += elapsed;
			time_stats.arm += elapsed_us(&lastval, &armval);
			time_stats.draw += elapsed_us(&armval, &drawval);
		}
		lastval = currentval;

		delaytime += elapsed;
		//drawscre++;
		if (delaytime>=iomdtimer)
		{
			//printf("delaytime: %d\n",delaytime/2000);
			gentimerirq();
			network_nat_poll();
			podulerom_mouse_wheel_poll();
			iomdtimer+=2000;
			if (jit_stats) {
				GetSysTime(&drawval);
				time_stats.timers += elapsed_us(&currentval, &drawval);
			}
			//drawscre++;
			
		}
		videodelay += elapsed;
		if (videodelay >= videonext)
		{
			drawscre++;
			videonext += 16667; /* 60 Hz */


		}
	
		if (inscount >= 0x20000) {
			instruction_count += inscount;
			time_stats.minstructions += inscount / 1e6;
			inscount = 0;
		}
		totsecs += elapsed;
		if (early_checks > 0)
		{
			early_check_time += elapsed;
			if (early_check_time >= EARLY_CHECK_INTERVAL)
			{
				early_check_time = 0;
				early_checks--;
				DoMethod(app, MUIM_Application_PushMethod, MyObj, 1, MUIM_RPCEmu_CheckSize);
			}
		}
		if (jit_stats) {
			time_stats_print();
		}

		if (totsecs>=1000000)
		{
			/* Instructions per microsecond is the same as MIPS */
			mips = (double) instruction_count / (double) totsecs;
			instruction_count=0;
			DoMethod(app, MUIM_Application_PushMethod, MyObj, 1, MUIM_RPCEmu_Mips);
			totsecs=0;
		}
		if (!running1)
		{
			return NULL;
		}
//}		
	
	

	}
	return NULL;
}

/**
 * The emulation thread. It has to both open and close the sound output and
 * the network, as those belong to the task that opened them.
 */
static void *
emulation_thread(void *threadid)
{
	void *result;

	sound_init();
	network_morphos_open();
	idle_timer = create_timer(UNIT_MICROHZ);
	result = vidcthreadrunner3(threadid);
	fdc_image_eject(0);
	fdc_image_eject(1);
	delete_timer(idle_timer);
	idle_timer = NULL;
	network_morphos_close();
	sound_thread_close();

	return result;
}



/**
 * Try to get the lock protecting the state shared with the video thread.
 * The video thread holds it all the time it is drawing.
 *
 * @return 1 if the lock was obtained, 0 if the video thread is busy
 */
int
vidctrymutex(void)
{
	return pthread_mutex_trylock(&video_mutex) == 0;
}

void
vidcreleasemutex(void)
{
	if (pthread_mutex_unlock(&video_mutex))
	{
		printf("Releasing vidc mutex failed\n");
	}
}

/**
 * Ask the main task to fit the window to a new screen mode. MUI objects may
 * only be used by the main task, so the request goes through its queue.
 *
 * thread: emulation
 */
void
vidc_request_resize(int x, int y)
{
	static int last_x = -1, last_y = -1;

	/* Modes below the minimum size get here on every frame */
	if (x == last_x && y == last_y)
	{
		return;
	}
	last_x = x;
	last_y = y;
	wanted_width = x;
	wanted_height = y;
	DoMethod(app, MUIM_Application_PushMethod, MyObj, 1, MUIM_RPCEmu_Resize);
	early_checks = EARLY_CHECKS;
	early_check_time = 0;
}

/* Must be called without holding the video mutex */
void
vidcwakeupthread(void)
{
	pthread_mutex_lock(&video_mutex);
	video_wakeup = TRUE;
	pthread_cond_signal(&video_cond);
	pthread_mutex_unlock(&video_mutex);
}

static void *
vidcthreadrunner2(void *threadid)
{
	video_task = FindTask(NULL);

	if (pthread_mutex_lock(&video_mutex))
	{
		printf("Cannot lock mutex\n");
		return NULL;
	}

	while (working)
	{
		/* The mutex is released while waiting, and held again on return */
		while (working && !video_wakeup)
		{
			if (pthread_cond_wait(&video_cond, &video_mutex))
			{
				printf("pthread_cond_wait failed\n");
				pthread_mutex_unlock(&video_mutex);
				return NULL;
			}
		}
		if (!working)
		{
			break;
		}
		video_wakeup = FALSE;

		vidcthread();
	}

	pthread_mutex_unlock(&video_mutex);
	return NULL;
}

void
vidcstartthread(void)
{
	if (pthread_create(&video_thread2, NULL, vidcthreadrunner2, NULL) == 0)
	{
		video_thread_started = TRUE;
	}
	else
	{
		printf("Couldn't create vidc thread\n");
	}
}

struct timerequest *create_timer(ULONG unit)
{
    /* return a pointer to a timer request.  If any problem, return NULL */
    LONG error2;
    struct MsgPort *timerport;
    struct timerequest *TimerIO;

    timerport = CreatePort(0, 0);
    if (timerport == NULL) {
		printf("timerport == NULL\n");
        return (NULL);
	}

    TimerIO = (struct timerequest *)
              CreateExtIO(timerport, sizeof(struct timerequest));
    if (TimerIO == NULL)
    {
        DeletePort(timerport); /* Delete message port */
		printf("no timerio\n");
        return (NULL);
    }

    error2 = OpenDevice(TIMERNAME, unit, (struct IORequest *)TimerIO, 0L);
    if (error2 != 0)
    {
		printf("opendevice fail\n");
        delete_timer(TimerIO);
        return (NULL);
    }
    return (TimerIO);
}

#ifdef DEVICES_TIMER_H_TIMEVAL_CAMELCASE
struct TimeVal time_delay(struct TimeVal *tv, LONG unit)
#else
struct timeval time_delay(struct timeval *tv, LONG unit)
#endif
{
	struct timerequest tr2;
#ifdef DEVICES_TIMER_H_TIMEVAL_CAMELCASE
	struct TimeVal tv2;
#else
	struct timeval tv2;
#endif
	//printf("time_delay\n");
    /* any nonzero return says timedelay routine didn't work. */
 /*   if (tr == NULL) {
		printf("TR NULL\n");
		tr=&tr2;
	}*/
      //  return (*tv);
	//tr = create_timer(0);
	GetSysTime(&tv2);
    //wait_for_timer(tr, tv);
	//*tv = tr->tr_time;
    /* deallocate temporary structures */
    //delete_timer(tr);
    return (tv2);
}

#ifdef DEVICES_TIMER_H_TIMEVAL_CAMELCASE
void wait_for_timer(struct timerequest *tr, struct TimeVal *tv)
#else
void wait_for_timer(struct timerequest *tr, struct timeval *tv)
#endif
{

    tr->tr_node.io_Command = TR_GETSYSTIME; /* add a new timer request */

    /* structure assignment */
    //tr->tr_time = *tv;

    /* post request to the timer -- will go to sleep till done */
    DoIO((struct IORequest *)tr);
}

void delete_timer(struct timerequest *tr)
{
    struct MsgPort *tp;

    if (tr != 0)
    {
        tp = tr->tr_node.io_Message.mn_ReplyPort;

        if (tp != 0)
            DeletePort(tp);

        CloseDevice((struct IORequest *)tr);
        DeleteExtIO((struct IORequest *)tr);
    }
}
