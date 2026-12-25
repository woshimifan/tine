/* tine for X11
   (C) mifan 2026 MIT */

#include <X11/Xlib.h>
#include <unistd.h>
#include <stdlib.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <signal.h>
#include <poll.h>

enum {
	Normal,
	Sweeping,
	MidSweeping,
	Picking
};

struct geom {
	int x, y, w, h;
};

/*todo: reduce amount of globals*/
static int fifofd = -1, mode = Normal, screen, 
	sloppyraise = 0, sloppyinput = 0, borderwidth = 0;
static unsigned long bordercol, focusbordercol, sweepbgcol;
static Display *display;
static Window root, sweepbox, picked, focusedwindow, raisedwindow;
static struct geom lastsweep;
static char *m1, *m2, *m3, *after;
static Cursor defaultcursor, actioncursor;

static void handlexevent(XEvent *e);
static void handletineevent(int fd);
static void buttonpress(XEvent *e);
static void buttonrelease(XEvent *e);
static void maprequest(XEvent *e);
static void notifyenter(XEvent *e);
static void notifymotion(XEvent *e);
static void cmdkill(char *str, int len);
static void takecol(char *str, int len, unsigned long *value);
static void takestr(char *str, int len, char **value);
static void changemode(int newmode);
static void focus(Window window, int raise);
static void runsh(char *script);
static void eprint(int err, char *fmt, ...);
static void *emalloc(void *p, size_t len);
static int xerror() {return 0;}

int
main(void) {
	if(!(display = XOpenDisplay(0)))
		eprint(1, "cannot open display\n");
	
	screen = DefaultScreen(display);
	root = RootWindow(display, screen);
	int xfd = ConnectionNumber(display);
	
	bordercol = WhitePixel(display, screen);	
	focusbordercol = WhitePixel(display, screen);
	sweepbgcol = WhitePixel(display, screen);	

	defaultcursor = XCreateFontCursor(display, 68);
	actioncursor = XCreateFontCursor(display, 32);	
	XDefineCursor(display, root, defaultcursor);

	unlink("/tmp/tine");
	if(mkfifo("/tmp/tine", 0600))
		eprint(1, "cannot create fifo at /tmp/tine\n");
	if((fifofd = open("/tmp/tine", O_RDONLY | O_NONBLOCK)) == -1)
		eprint(1, "cannot open fifo at /tmp/tine\n");
	
	signal(SIGCHLD, SIG_IGN);
	XSelectInput(display, root, SubstructureRedirectMask);
	
	struct pollfd fds[2];
	fds[0].fd = xfd;
	fds[0].events = POLLIN;
	fds[1].fd = fifofd;
	fds[1].events = POLLIN; 

	XGrabButton(display, Button1, AnyModifier, root, False, 
		ButtonPressMask | PointerMotionMask | ButtonReleaseMask, 
		GrabModeSync, GrabModeAsync, None, None);
	XGrabButton(display, Button2, AnyModifier, root, False, 
		ButtonPressMask | PointerMotionMask | ButtonReleaseMask, 
		GrabModeSync, GrabModeAsync, None, None);
	XGrabButton(display, Button3, AnyModifier, root, False, 
		ButtonPressMask | PointerMotionMask | ButtonReleaseMask, 
		GrabModeSync, GrabModeAsync, None, None);
	
	XSetErrorHandler(xerror);
	XEvent event;
	for(;;) {
		handlexevent(&event);
		handletineevent(fifofd);
		
		fds[1].fd = fifofd;
		poll(fds, 2, -1);
	}
}

static void
handlexevent(XEvent *e) {
	while (XPending(display)) {
		XNextEvent(display, e);            
		switch(e->type) {
			case ButtonPress:       buttonpress(e);         break;
			case ButtonRelease:     buttonrelease(e);       break;
			case MapRequest:        maprequest(e);          break;
			case EnterNotify:       notifyenter(e);         break;
			case MotionNotify:      notifymotion(e);        break;
		}
	} 
}

static void
handletineevent(int fd) {
	if(fd < 0)
		return;
	
	static char buf[4096];
	int len = read(fd, buf, sizeof(buf) - 1);
	
	if(len == 0) {
		close(fifofd);
		fifofd = open("/tmp/tine", O_RDONLY | O_NONBLOCK);
	}
	if(len <= 0)
		return;

	buf[len] = '\0';
		
	if(!strncmp(buf, "die", 3)) 			eprint(0, "");
	else if(!strncmp(buf, "kill", 4))		{if(len <= 5) return; cmdkill(buf + 5, len - 5);}
	else if(!strncmp(buf, "m1", 2)) 		{if(len <= 3) return; takestr(buf + 3, len - 3, &m1);}
	else if(!strncmp(buf, "m2", 2)) 		{if(len <= 3) return; takestr(buf + 3, len - 3, &m2);}
	else if(!strncmp(buf, "m3", 2)) 		{if(len <= 3) return; takestr(buf + 3, len - 3, &m3);}
	else if(!strncmp(buf, "bordercol", 9)) 		{if(len <= 10) return; takecol(buf + 10, len - 10, &bordercol);}
	else if(!strncmp(buf, "focusbordercol", 14)) 	{if(len <= 15) return; takecol(buf + 15, len - 15, &focusbordercol);}
	else if(!strncmp(buf, "sweepbgcol", 10)) 	{if(len <= 11) return; takecol(buf + 11, len - 11, &sweepbgcol);}
	else if(!strncmp(buf, "borderwidth", 11)) 	borderwidth = atoi(buf + 12);
	else if(!strncmp(buf, "sweep", 5)) 		{changemode(Sweeping); if(len <= 6) return; takestr(buf + 6, len - 6, &after);} 
	else if(!strncmp(buf, "pick", 4)) 		{changemode(Picking); if(len <= 5) return; takestr(buf + 5, len - 5, &after);} 
	else if(!strncmp(buf, "sloppyraise true", 16))	sloppyraise = 1;
	else if(!strncmp(buf, "sloppyraise false", 17))	sloppyraise = 0;
	else if(!strncmp(buf, "sloppyinput true", 16))	sloppyinput = 1;
	else if(!strncmp(buf, "sloppyinput false", 17))	sloppyinput = 0;
}

static void
cmdkill(char *str, int len) {
	if(strstr(str, "picked")) {
		if(picked)
			XDestroyWindow(display, picked);
		picked = 0;
		return;
	}

	XDestroyWindow(display, strtoul(str, 0, 10));
}

static void
takecol(char *str, int len, unsigned long *value) {
	if(len < 7)
		return;

	Colormap colormap = DefaultColormap(display, screen);
	XColor color;

	str[7] = '\0';

	if(!(XParseColor(display, colormap, str, &color)) 
		|| !(XAllocColor(display, colormap, &color)))
			return;

	*value = color.pixel;
}

static void
takestr(char *str, int len, char **value) {
	if(len <= 1)
		return;
	
	*value = emalloc(*value, len);
	memcpy(*value, str, len - 1);
	(*value)[len - 1] = '\0';
}

static void
changemode(int new) {
	mode = new;

	if(new == Picking || new == Sweeping) {
		XDefineCursor(display, root, actioncursor);
		XGrabPointer(display, root, False,
				ButtonPressMask | ButtonReleaseMask | PointerMotionMask,
				GrabModeAsync, GrabModeAsync, None, actioncursor, CurrentTime);	
	} else if(new == Normal) {
		XDefineCursor(display, root, defaultcursor);
		XUngrabPointer(display, CurrentTime);
	}
}

static void
focus(Window window, int raise) {
	if(!window || window == sweepbox)
		return;

	if(focusedwindow != window) {
		if(focusedwindow)
			XSetWindowBorder(display, focusedwindow, bordercol);
		XSetWindowBorder(display, window, focusbordercol);
		XSetInputFocus(display, window, RevertToParent, CurrentTime);
		focusedwindow = window;
	}

	if(raise && window != raisedwindow) {
		XRaiseWindow(display, window);
		raisedwindow = window;
	}
}

static void
buttonpress(XEvent *e) {
	if(mode == MidSweeping)
		changemode(Normal);

	if(mode == Sweeping) {
		changemode(MidSweeping);
		
		lastsweep.x = e->xbutton.x_root;
		lastsweep.y = e->xbutton.y_root;
		
		sweepbox = XCreateSimpleWindow(display, root,
			lastsweep.x, lastsweep.y, 1, 1,
			0, 0, sweepbgcol);
		
		XMapWindow(display, sweepbox);
		XAllowEvents(display, AsyncPointer, e->xbutton.time);
	} else if(mode == Picking) {
		if(e->xbutton.subwindow)
			picked = e->xbutton.subwindow;

		runsh(after);
		free(after);
		after = 0;
		
		changemode(Normal);
		XAllowEvents(display, AsyncPointer, e->xbutton.time);
	} else if(mode == Normal) {
		if(e->xbutton.subwindow == None) {
			switch(e->xbutton.button) {
				case Button1:	runsh(m1); 	break;
				case Button2:	runsh(m2); 	break;
				case Button3:	runsh(m3); 	break;
			}
			XAllowEvents(display, AsyncPointer, e->xbutton.time);
		} else {
			focus(e->xbutton.subwindow, 1);
			XAllowEvents(display, ReplayPointer, e->xbutton.time);
		}
	}
}

static void 
buttonrelease(XEvent *e) {
	if(mode != MidSweeping) 
		return;
	
	if(e->xbutton.x_root < lastsweep.x)
		lastsweep.x = e->xbutton.x_root;
	if(e->xbutton.y_root < lastsweep.y)
		lastsweep.y = e->xbutton.y_root;	

	changemode(Normal);

	runsh(after);
	free(after);
	after = 0;
}

static void 
maprequest(XEvent *e) {
	Window window = e->xmaprequest.window;
	if(window == sweepbox)
		return;
	
	if(sweepbox && mode != MidSweeping)
		XDestroyWindow(display, sweepbox);

	XSelectInput(display, window, StructureNotifyMask | EnterWindowMask);

	if(lastsweep.w && lastsweep.h) {
		XMoveResizeWindow(display, window, 
		lastsweep.x, lastsweep.y,
		lastsweep.w, lastsweep.h);
		memset(&lastsweep, 0, sizeof(struct geom));
	}

	XSetWindowBorder(display, window, bordercol);
	XSetWindowBorderWidth(display, window, borderwidth);
	
	focus(window, 1);
	XMapWindow(display, window);
}

static void
notifyenter(XEvent *e) {
	if(mode != Normal)
		return;

	if(sloppyinput)
		focus(e->xcrossing.window, sloppyraise);
	else if(sloppyraise && e->xcrossing.window != raisedwindow) {
		XRaiseWindow(display, e->xcrossing.window);
		raisedwindow = e->xcrossing.window;
	}
}

static void 
notifymotion(XEvent *e) {
	if(mode != MidSweeping) 
		return;
	
	int x = lastsweep.x, y = lastsweep.y, w, h;

	if(e->xmotion.x_root < lastsweep.x)
		x = e->xmotion.x_root;
	if(e->xmotion.y_root < lastsweep.y)
		y = e->xmotion.y_root;

	w = abs(e->xmotion.x_root - lastsweep.x);
	h = abs(e->xmotion.y_root - lastsweep.y);
	
	if(w < 1)
		w = 1;
	if(h < 1)
		h = 1;

	lastsweep.w = w;
	lastsweep.h = h;
	
	XMoveResizeWindow(display, sweepbox, x, y, w, h);
}

static void
runsh(char *script) {
	if(!script || fork() != 0)
		return;
	if(display)
		close(ConnectionNumber(display));
	if(fifofd)
		close(fifofd);
	
	setsid();
	execl("/bin/sh", "sh", "-c", script, (char *)0); /* todo; dont hardcode shell - could just use flag idk*/
	_exit(1);
}

static void
eprint(int err, char *fmt, ...) {
	va_list ap;

	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);

	unlink("/tmp/tine");
	if(fifofd)
		close(fifofd);
	if(display)
		XCloseDisplay(display);
	exit(err);
}

static void
*emalloc(void *p, size_t len) {
	void *res;

	if(p)
		res = realloc(p, len);
	else
		res = malloc(len);
	
	if(!res)
		eprint(1, "malloc of %d bytes failed", len);
	return res;
}
