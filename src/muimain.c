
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
#include "hostfs.h"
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
#include <proto/utility.h>
#include <proto/asl.h>
#include <proto/muimaster.h>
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
APTR mipscount;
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
#define MUIM_RPCEmu_Reset  (TAG_USER | 0x52500002) /* Reset the emulated machine */
#define MUIM_RPCEmu_Mips   (TAG_USER | 0x52500003) /* Show a new MIPS value */
#define MUIM_RPCEmu_Fullscreen (TAG_USER | 0x52500004) /* Swap between window and fullscreen */

struct MUIP_RPCEmu_Resize { ULONG MethodID; LONG width; LONG height; };

static volatile BOOL reset_requested = FALSE; /* Set by the Reset button, handled by the emulation thread */

struct Data {
	int sizex;
	int sizey;
	BOOL showpointer;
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
	MUI_DeleteCustomClass(mcc);
	exit(20);
}


/***************************************************************************/
/* Window and fullscreen mode                                              */
/***************************************************************************/

/* All of this is only changed by the main task. The video thread reads
   display_ready and fullscreen_screen while it holds video_mutex, so the main
   task must hold it as well when it changes them. */
static BOOL display_ready = TRUE;               /* The window is open, it may be drawn in */
static struct Screen *fullscreen_screen = NULL; /* Our own screen, NULL in window mode */
static int picture_width = 640;                 /* Size of the current screen mode of RISC OS */
static int picture_height = 480;
static APTR toolbar;                            /* The row with the Reset button and the MIPS */

/* The way back to window mode */
static struct Screen *window_screen = NULL;     /* The screen the window was on */
static BOOL window_screen_locked = FALSE;
static LONG window_left, window_top;
static LONG window_max_width, window_max_height; /* Largest picture that fits on that screen */

/* Set after fullscreen mode: the object then has exactly the size of the
   picture. MUI remembers the size of the fullscreen window, and if the window
   gets its size only after it is opened again, the layout stays that of the
   fullscreen window: the bottom of the picture was missing. */
static BOOL window_fixed_size = FALSE;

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
	if (!display_ready)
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
	window_max_width = window_screen->Width - (w->Width - _mwidth(MyObj));
	window_max_height = window_screen->Height - (w->Height - _mheight(MyObj));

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
	window_fixed_size = !full;

	set(toolbar, MUIA_ShowMe, !full);
	SetAttrs(window,
	         MUIA_Window_Screen,      full ? screen : window_screen,
	         MUIA_Window_Borderless,  full,
	         MUIA_Window_DragBar,     !full,
	         MUIA_Window_CloseGadget, !full,
	         MUIA_Window_DepthGadget, !full,
	         MUIA_Window_Title,       full ? NULL : "RPCEmu for MorphOS",
	         MUIA_Window_LeftEdge,    full ? 0 : window_left,
	         MUIA_Window_TopEdge,     full ? 0 : window_top,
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
	msg->MinMaxInfo->MaxWidth  += 1920;

	msg->MinMaxInfo->MinHeight += 40;
	msg->MinMaxInfo->DefHeight += 400; //480;
	msg->MinMaxInfo->MaxHeight += 1080;

	if (fullscreen_screen != NULL)
	{
		/* As large as the screen, whatever its size is */
		msg->MinMaxInfo->DefWidth  = MAX(msg->MinMaxInfo->DefWidth, fullscreen_screen->Width);
		msg->MinMaxInfo->DefHeight = MAX(msg->MinMaxInfo->DefHeight, fullscreen_screen->Height);
		msg->MinMaxInfo->MaxWidth  = MUI_MAXMAX;
		msg->MinMaxInfo->MaxHeight = MUI_MAXMAX;
	}
	else if (window_fixed_size)
	{
		/* The window can't be larger than its screen */
		const LONG width = MAX(100, MIN(picture_width, window_max_width));
		const LONG height = MAX(40, MIN(picture_height, window_max_height));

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

	MUI_RequestIDCMP(obj,IDCMP_MOUSEBUTTONS|IDCMP_RAWKEY|IDCMP_MOUSEMOVE|IDCMP_INACTIVEWINDOW);

	return(TRUE);
}


SAVEDS ULONG mCleanup(struct IClass *cl,Object *obj,Msg msg)
{
	struct Data *data = INST_DATA(cl,obj);

	/* The window is going away, a new one starts with the normal pointer */
	data->showpointer = TRUE;

	MUI_RejectIDCMP(obj,IDCMP_MOUSEBUTTONS|IDCMP_RAWKEY|IDCMP_MOUSEMOVE|IDCMP_INACTIVEWINDOW);
	return(DoSuperMethodA(cl,obj,msg));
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
                printf("key: 0x%x\n",imsg->Code);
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
		 case IDCMP_MOUSEMOVE:
		 {

			 /* Hide the host pointer above the picture, where RISC OS draws its own */
			 BOOL show = !_isinpicture(mx, my);
			 int left, top, width, height;

			 if (show != data->showpointer)
			 {
				 SetWindowPointer(_window(obj), WA_PointerType,
				                  show ? POINTERTYPE_NORMAL : POINTERTYPE_INVISIBLE, TAG_DONE);
				 data->showpointer = show;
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
					 /* Clicks on the Reset button etc. are not for RISC OS */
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
						 mouse_mouse_press(swap_mouse ? MOUSE_MENU : MOUSE_ADJUST);
					 break;
				 case MENUUP:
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
** Fit the window to a new screen mode. Always runs in the main task, see
** vidc_request_resize().
*/

SAVEDS ULONG mResize(struct IClass *cl,Object *obj,struct MUIP_RPCEmu_Resize *msg)
{
	struct Window *w = NULL;

	if (fullscreen_screen != NULL && msg->width == picture_width && msg->height == picture_height)
	{
		return(0); /* The screen already has this size */
	}
	picture_width = msg->width;
	picture_height = msg->height;
	if (fullscreen_screen != NULL)
	{
		display_switch(TRUE); /* To a screen of the new size */
		return(0);
	}
	if (window_fixed_size)
	{
		/* Let MUI ask for the size again, it then resizes the window itself */
		Object *parent = NULL;

		get(obj, MUIA_Parent, &parent);
		if (parent && DoMethod(parent, MUIM_Group_InitChange))
		{
			DoMethod(parent, MUIM_Group_ExitChange);
		}
		return(0);
	}

	get(window, MUIA_Window_Window, &w);
	if (w)
	{
		/* Above the picture are the title bar and the button row, but below it
		   only the object's frame and the window border */
		LONG width  = _mleft(obj)*2 + msg->width;
		LONG height = _mtop(obj) + msg->height
		            + (_bottom(obj) - _mbottom(obj)) + w->BorderBottom;

		set(window, MUIA_Window_Height, height);
		set(window, MUIA_Window_Width, width);
	}
	return(0);
}


/*
** Show the MIPS value the emulation thread has measured.
*/

SAVEDS ULONG mMips(struct IClass *cl,Object *obj,Msg msg)
{
	char text[32];

	snprintf(text, sizeof(text), "mips: %0.2f", mips);
	set(mipscount, MUIA_Text_Contents, text); /* MUI makes its own copy */
	return(0);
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
		case MUIM_RPCEmu_Resize: return(mResize   (cl,obj,(APTR)msg));
		case MUIM_RPCEmu_Reset : reset_requested = TRUE; return(0);
		case MUIM_RPCEmu_Mips  : return(mMips     (cl,obj,(APTR)msg));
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
	APTR  button;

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

	app = ApplicationObject,
		MUIA_Application_Title      , "RPCEmu",
		//MUIA_Application_Version    , "$VER: Class3 20.164 (04.04.03)",
		//MUIA_Application_Copyright  , "© 1993 Stefan Stuntz",
		//MUIA_Application_Author     , "Stefan Stuntz",
		//MUIA_Application_Description, "Demonstrate the use of custom classes.",
		MUIA_Application_Base       , "RPCEMU",

		SubWindow, window = WindowObject,
			MUIA_Window_Title, "RPCEmu for MorphOS",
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
			   //MUIA_InnerTop,    0,
			   MUIA_InnerBottom, 0,
				
				Child, toolbar = HGroup,
					Child, button=SimpleButton("Reset"),
					Child, mipscount = TextObject,
						TextFrame,
						MUIA_Background, MUII_TextBack,
						MUIA_Text_PreParse, "\33c",
						MUIA_Text_Contents, "mips",
						End,
					End,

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


	//set(button,MUIA_Text_SetVMax,FALSE);
	//set(window,MUIA_Window_ActiveObject,button);
	//set(mipscount,MUIA_Text_Contents,"test1");
	//DoMethod(mipscount,MUIM_Set,MUIA_String_Contents, "banan1");
	//set(window,MUIA_Window_DefaultObject, MyObj);
	//DoMethod(mipscount,MUIM_Set,MUIA_String_Contents, "banan2");
	//set(mipscount,MUIA_Text_Contents, "test2");
	if (!app)
	{
		printf("Could not create application.\n");
		if (mcc)
			MUI_DeleteCustomClass(mcc);
		return(20);
	}

	/* Keep the button at its minimum width, the MIPS counter gets the rest */
	set(button,MUIA_HorizWeight,0);
	DoMethod(button,MUIM_Notify,MUIA_Pressed,FALSE,
		MyObj,1,MUIM_RPCEmu_Reset);
	DoMethod(window,MUIM_Notify,MUIA_Window_CloseRequest,TRUE,
		app,2,MUIM_Application_ReturnID,MUIV_Application_ReturnID_Quit);
	set(window,MUIA_Window_Open,TRUE);
	//DoMethod(mipscount,MUIM_Set,MUIA_String_Contents,"banan");
	//set(mipscount,MUIA_Text_Contents,"test3");
   if (Init_Libs())
	{
    printf("hello\n");
	int oldcputime=0;
	get(window,MUIA_Window_Window,&win);
	if (!win)
	{
		printf("Could not open window.\n");
		MUI_DisposeObject(app);
		MUI_DeleteCustomClass(mcc);
		return(20);
	}
    /*win = OpenWindowTags(NULL,
						 WA_InnerWidth, winw, WA_InnerHeight, winh, WA_AutoAdjust, TRUE, WA_Title, "RPCEmu for MorphOS", WA_CloseGadget,TRUE,
                         WA_DepthGadget,TRUE,WA_DragBar,TRUE,WA_IDCMP,IDCMP_CLOSEWINDOW|IDCMP_REFRESHWINDOW|IDCMP_RAWKEY|IDCMP_MOUSEMOVE|IDCMP_MOUSEBUTTONS,
                         WA_SimpleRefresh,FALSE,WA_Activate,TRUE,WA_Flags, WFLG_REPORTMOUSE,TAG_DONE);

	*/
    winport=win->UserPort;
	float ggg =(800.0*600.0)/(640.0*480.0);
	//DoMethod(mipscount,MUIM_Set,MUIA_String_Contents,"banan");
	//set(mipscount,MUIA_Text_Contents,"test4");
	running1=1;
	
    //init_pointer ();
    fdc_init();
    initvideo();

    

    cp15_init();
    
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
   
    mem_reset(256,8);
    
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


	    
	

	
	
    dumpregs();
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

		while (DoMethod(app, MUIM_Application_NewInput, &sigs) != MUIV_Application_ReturnID_Quit)
		{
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
        	//fdc_image_save(discname[0], 0);
        	//fdc_image_save(discname[1], 1);
        	free(vram);
        	free(ram00);
        	free(ram01);
        	free(rom);
        	savecmos();
        	//config_save(&config);
			//free_pointer ();
    		
		//CloseWindow(win);
	printf("after free\n");
	display_close();
	window_forget();
	printf("after win close\n");
	MUI_DisposeObject(app);     /* dispose all objects. */
	printf("after dispose \n");
	MUI_DeleteCustomClass(mcc); /* delete the custom class. */
	printf("after custclas\n");
	   closevideo();
	
		Cleanup_Libs();
	}
		printf("before return\n");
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
	    kcallback || mcallback || fdccallback || idecallback || key_get != key_put)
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

	mem_reset(256, 8);
	cp15_reset(CPUModel_SA110);
	resetarm(CPUModel_SA110);
	keyboard_reset();
	memset(key_down, 0, sizeof(key_down));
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
	//set(mipscount,MUIA_Text_Contents,"test7");
	//DoMethod(mipscount,MUIM_Set,MUIA_String_Contents,"banan");
	GetSysTime(&lastval);
    while (working && running1!=0)
    {
		int exec_count=0;
		
		if (!running1)
		{
			printf("running10\n");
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
		if (fdccallback) {
			fdccallback -= 100;
			if (fdccallback <= 0) {
				fdccallback = 0;
				fdc_callback();
			}
		}
		if (idecallback) {
			idecallback -= 10;
			if (idecallback <= 0) {
				idecallback = 0;
				callbackide();
			}
		}
		if (motoron) {
			//disc_poll();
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
			printf("running1a\n");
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
			printf("running1\n");
			return NULL;
		}
//}		
	
	

	}
	printf("exit thread\n");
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
	DoMethod(app, MUIM_Application_PushMethod, MyObj, 3, MUIM_RPCEmu_Resize, x, y);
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
    printf("START THREAD\n");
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
