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
#include <ctype.h>

static struct {
	int sloppyinput, sloppyraise, borderwidth, lazyborderclick;
	unsigned long bordercol, focusbordercol, sweepbgcol;
	char *m1, *m2, *m3, *bm3, *bm2, *bm1;
} cfg = { .bordercol = -1, .focusbordercol = -1, .sweepbgcol = -1,
	.sloppyinput = 0, .sloppyraise = 0, .borderwidth = 0,
	.m1 = 0, .m2 = 0, .m3 = 0, .bm1 = 0, .bm2 = 0, .bm3 = 0};

static Display *dpy;
/* the addition of entered has caused me a little discontent, kindof because of
   this global but also because of the newfound boilerplate in handletineevent.
   a good way to solve this would probably be to use a pipe instead of a fifo,
   because then we could just return a window id for picked and ignore it
   ourselves, and add a 'lastentered' command to return entered and otherwise
   ignore it. same with focus. todo switch to a pipe? */
static Window root, entered;
static int screen;

static void handlexevent(XEvent *ev);
static void maprequest(XEvent *ev, int x, int y, int w, int h);
static void notifyenter(XEvent *ev);
static void buttonpress(XEvent *ev);

static int handletineevent(int fd);
static void sweep(char *after, Window win);
static Window pick(char *after);
static void move(Window w, int sx, int sy);
static unsigned long takecol(char *str);

static void center(Window w);
static void focus(Window w);

static int changecursor(int type); enum { Normal, Crosshair, Fleur };

static void runsh(char *script);

static int xerror() {return 0;}

int
main(void) {
	XSetErrorHandler(xerror);
	
	if(!(dpy = XOpenDisplay(0))) {
		fprintf(stderr, "cannot open dpy\n");
		exit(1);
	}		
	
	screen = DefaultScreen(dpy);
	root = RootWindow(dpy, screen);
	int xfd = ConnectionNumber(dpy), fifofd;

	unlink("/tmp/tine");
	if(mkfifo("/tmp/tine", 0600)) {
		fprintf(stderr, "could not create fifo at /tmp/tine");
		exit(1);
	}
	if((fifofd = open("/tmp/tine", 
	O_RDONLY | O_NONBLOCK | O_CLOEXEC)) == -1) {
		fprintf(stderr, "could not open fifo at /tmp/tine");
		exit(1);
	}

	signal(SIGCHLD, SIG_IGN);
	XSelectInput(dpy, root, SubstructureRedirectMask);

	XGrabButton(dpy, Button1, AnyModifier, root, True, 
			ButtonPressMask | PointerMotionMask | ButtonReleaseMask,
			GrabModeSync, GrabModeAsync, 0, 0);
	XGrabButton(dpy, Button2, AnyModifier, root, True, 
			ButtonPressMask | PointerMotionMask | ButtonReleaseMask,
			GrabModeSync, GrabModeAsync, 0, 0);
	XGrabButton(dpy, Button3, AnyModifier, root, True, 
			ButtonPressMask | PointerMotionMask | ButtonReleaseMask,
			GrabModeSync, GrabModeAsync, 0, 0);

	changecursor(Normal);
	
	XEvent ev;
	for(;;) {
		handlexevent(&ev);
		fifofd = handletineevent(fifofd);
		
		poll((struct pollfd[2]){
			{.fd = xfd, .events = POLLIN},
			{.fd = fifofd, .events = POLLIN}}, 2, -1);
	}
}

static void
handlexevent(XEvent *ev) {
	while (XPending(dpy)) {
		XNextEvent(dpy, ev);
		switch(ev->type) {
			case MapRequest:        
				maprequest(ev, 0, 0, 0, 0);		
				break;
			case EnterNotify:	notifyenter(ev);	break;
			case ButtonPress: 	buttonpress(ev);	break;
		}
	} 
}

static void
maprequest(XEvent *ev, int x, int y, int w, int h) {
	Window win = ev->xmaprequest.window;
	XSelectInput(dpy, win, StructureNotifyMask | EnterWindowMask);

	XSetWindowBorderWidth(dpy, win, cfg.borderwidth);
	focus(win);
	
	if(x && y && w && h)
		XMoveResizeWindow(dpy, win, x, y, w, h);
	else
		center(win);

	XMapWindow(dpy, win);
}

static void
notifyenter(XEvent *ev) {
	entered = ev->xcrossing.window;

	if(cfg.sloppyraise)
		XRaiseWindow(dpy, ev->xcrossing.window);
	if(cfg.sloppyinput)
		focus(ev->xcrossing.window);
	if(!cfg.lazyborderclick) 
		return;

	if(ev->xcrossing.state & Button1Mask)
		runsh(cfg.bm1);
	else if(ev->xcrossing.state & Button2Mask)
		runsh(cfg.bm2);
	else if(ev->xcrossing.state & Button3Mask)
		runsh(cfg.bm3);
}

static void
buttonpress(XEvent *ev) { /* it has grown quite ugly */
	if(ev->xbutton.subwindow != 0) {	
		XWindowAttributes a;
		XGetWindowAttributes(dpy, ev->xbutton.subwindow, &a);

		if(cfg.borderwidth && (ev->xbutton.x < 0 || ev->xbutton.y < 0
		|| ev->xbutton.x >= a.width || ev->xbutton.y >= a.height)) {	
			switch(ev->xbutton.button) {
				case Button1:   runsh(cfg.bm1);      break;
				case Button2:   runsh(cfg.bm2);      break;
				case Button3:   runsh(cfg.bm3);      break;
			}
		}

		focus(ev->xbutton.subwindow);
		XRaiseWindow(dpy, ev->xbutton.subwindow);
		XAllowEvents(dpy, ReplayPointer, ev->xbutton.time);
		return;
	}

	switch(ev->xbutton.button) {
		case Button1:   runsh(cfg.m1);      break;
		case Button2:   runsh(cfg.m2);      break;
		case Button3:   runsh(cfg.m3);      break;
	}
	XAllowEvents(dpy, AsyncPointer, ev->xbutton.time);
}

static int
handletineevent(int fd) {
	if(fd < 0)
		return 0;

	static Window picked;
	static char buf[4096];
	int len = read(fd, buf, sizeof(buf) - 1);

	if(len <= 0) {
		close(fd);
		return open("/tmp/tine", O_RDONLY | O_NONBLOCK | O_CLOEXEC); 
	}

	while(len > 0 && isspace(buf[len - 1])) len--;
	buf[len] = '\0';

	if(!strncmp(buf, "die", 3)) exit(0);

	else if(len < 4) return fd;
	else if(!strncmp(buf,"m1",2)) {free(cfg.m1); cfg.m1 = strdup(buf + 3);}
	else if(!strncmp(buf,"m2",2)) {free(cfg.m2); cfg.m2 = strdup(buf + 3);}
	else if(!strncmp(buf,"m3",2)) {free(cfg.m3); cfg.m3 = strdup(buf + 3);}
	else if(!strncmp(buf,"pick",4)) 
		if(len > 5) picked = pick(buf + 5); else picked = pick(0);
	
	else if(len < 6) return fd;
	else if(!strncmp(buf,"kill",4)) {
		if(strstr(buf, "picked")) XDestroyWindow(dpy, picked);
		if(strstr(buf, "entered")) XDestroyWindow(dpy, entered);
		else XDestroyWindow(dpy, strtoul(buf + 5, 0, 10));
	} else if(!strncmp(buf,"hide",4)) {
		if(strstr(buf, "picked")) XUnmapWindow(dpy, picked);
		if(strstr(buf, "entered")) XUnmapWindow(dpy, entered);
		else XUnmapWindow(dpy, strtoul(buf + 5, 0, 10));
	} else if(!strncmp(buf,"move",4)) {
		if(strstr(buf, "picked")) move(picked, -1, -1);
		else if(strstr(buf, "entered")) move(entered, -1, -1);
		else move(strtoul(buf + 5, 0, 10), -1, -1);
	}

	else if(len < 7) return fd;
	else if(!strncmp(buf,"sweep ",6)) sweep(buf + 6, 0);	

	else if(len < 9) return fd;
	else if(!strncmp(buf,"unhide",6)) {
		if(strstr(buf, "picked")) XMapWindow(dpy, picked);
		if(strstr(buf, "entered")) XMapWindow(dpy, entered);
		else XMapWindow(dpy, strtoul(buf + 7, 0, 10));
	} else if(!strncmp(buf,"reshape",7)) {
		if(strstr(buf, "picked")) { 
			XUnmapWindow(dpy, picked);
			sweep(0, picked); 
		} else if(strstr(buf, "entered")) { 
			XUnmapWindow(dpy, entered);
			sweep(0, entered);
		} else {
			XWindowAttributes a;
			if(!XGetWindowAttributes(dpy, 
			strtoul(buf + 8, 0, 10), &a)) return fd;

			XUnmapWindow(dpy, strtoul(buf + 8, 0, 10));
			sweep(0, strtoul(buf + 8, 0, 10));
		}
	} else if(!strncmp(buf,"borderm1",8)) 
		{free(cfg.bm1); cfg.bm1 = strdup(buf + 9);}
	else if(!strncmp(buf,"borderm2",8)) 
		{free(cfg.bm2); cfg.bm2 = strdup(buf + 9);}
	else if(!strncmp(buf,"borderm3",8)) 
		{free(cfg.bm3); cfg.bm3 = strdup(buf + 9);}

	else if(len < 11) return fd;
	else if(!strncmp(buf,"borderwidth",10)) 
		cfg.borderwidth = atoi(buf + 11); 
	
	else if(len < 15) return fd;
	else if(!strncmp(buf,"lazyborderclick",15)) {
		if(!strncmp(buf+16,"true",4)) cfg.lazyborderclick = 1;
		else if(!strncmp(buf+16,"false",5)) cfg.lazyborderclick = 0;
	}

	else if(len < 16) return fd;
	else if(!strncmp(buf,"sloppyinput",11)) {
		if(!strncmp(buf+12,"true",4)) cfg.sloppyinput = 1;
		else if(!strncmp(buf+12,"false",5)) cfg.sloppyinput = 0;
	} else if(!strncmp(buf,"sloppyraise",11)) {
		if(!strncmp(buf+12,"true",4)) cfg.sloppyraise = 1;
		else if(!strncmp(buf+12,"false",5)) cfg.sloppyraise = 0;
	}

	else if(len < 17) return fd;
	else if(!strncmp(buf,"bordercol",9)) cfg.bordercol = takecol(buf + 10);
	else if(!strncmp(buf,"sweepbgcol",10)) 
		cfg.sweepbgcol = takecol(buf + 11);

	else if(len < 22) return fd;
	else if(!strncmp(buf,"focusbordercol",14)) 
		cfg.focusbordercol = takecol(buf + 15);

	return fd;
}

static void
sweep(char *after, Window win) {
	if(changecursor(Crosshair))
		return;
	
	int sweeping = 0, x, y, w, h, sx, sy;

	Window sweepbox = XCreateSimpleWindow(dpy, root,
			0, 0, 1, 1, 0, 0, cfg.sweepbgcol);
	
	XEvent ev;
	for(;;) {
		XMaskEvent(dpy, ButtonPressMask | PointerMotionMask
		| ButtonReleaseMask, &ev);
		
		if(ev.type == ButtonPress && !sweeping) {
			sweeping = 1;
			
			sx = ev.xbutton.x_root;
			sy = ev.xbutton.y_root;
			
			XMoveWindow(dpy, sweepbox, sx, sy);
			XMapWindow(dpy, sweepbox);
		} else if(ev.type == MotionNotify && sweeping) {
			x = sx, y = sy;
			w = abs(sx - ev.xmotion.x_root);
			h = abs(sy - ev.xmotion.y_root);

			if(w < 1)
				w = 1;
			if(h < 1)
				h = 1;

			if(ev.xmotion.x_root < sx)
				x = sx - w;
			if(ev.xmotion.y_root < sy)
				y = sy - h;

			XMoveResizeWindow(dpy, sweepbox, x, y, w, h);
		} else if(ev.type == ButtonRelease && sweeping)
			break;
	}

	if(w >= 20 && h >= 20) {
		if(!after && win)
			XSendEvent(dpy, root, 0, SubstructureRedirectMask,
				&(XEvent){ .xmaprequest = {
					.type = MapRequest,
					.display = dpy,
					.parent = root,
					.window = win
				}});
					
		else if(after) runsh(after);

		for(;;) {
			XMaskEvent(dpy, SubstructureRedirectMask 
				| ButtonPressMask, &ev);

			if(ev.type == ButtonPress)
				break;
			else if(ev.type == MapRequest && 
			ev.xmaprequest.window != sweepbox) {
				maprequest(&ev, x, y, w, h);
				break;
			}
		}
	} else if(!after && win) XMapWindow(dpy, win);

	changecursor(Normal);
	XDestroyWindow(dpy, sweepbox);
}

static Window
pick(char *after) {
	if(changecursor(Crosshair))
		return 0; 
	
	XEvent ev;
	for(;;) {
		XMaskEvent(dpy, ButtonPressMask, &ev);
		if(ev.xbutton.subwindow) {
			runsh(after);
			break;
		} else break;
	}
	
	changecursor(Normal);
	return ev.xbutton.subwindow;
}

static void
move(Window w, int sx, int sy) {
	if(changecursor(Fleur))
		return;

	XWindowAttributes a;
	if(!XGetWindowAttributes(dpy, w, &a)) { changecursor(Normal); return; }
	XEvent ev;

	for(;;) {
		XMaskEvent(dpy, ButtonPressMask | ButtonReleaseMask
		| PointerMotionMask, &ev);
		if(ev.type == ButtonPress) { changecursor(Normal); return; }
		else if(ev.type == MotionNotify) {
			if(sx == -1) sx = ev.xmotion.x_root;
			if(sy == -1) sy = ev.xmotion.y_root;

			XMoveWindow(dpy, w, 
				a.x + (ev.xmotion.x_root - sx),
				a.y + (ev.xmotion.y_root - sy));
		} else if(ev.type == ButtonRelease) 
			{ changecursor(Normal); return; }
	}
}

static unsigned long
takecol(char *str) {
	static Colormap colormap;
	if(!colormap) colormap = DefaultColormap(dpy, screen);	
	
	XColor color;
	if(!XParseColor(dpy, colormap, str, &color) 
	|| !XAllocColor(dpy, colormap, &color)) 
		return -1;
	
	return color.pixel;
}

static void
center(Window window) {
	XWindowAttributes attributes;
	if(!XGetWindowAttributes(dpy, window, &attributes) 
		|| !attributes.width || !attributes.height)
		return;

	XMoveWindow(dpy, window,
		(DisplayWidth(dpy, screen) / 2) - (attributes.width / 2),
		(DisplayHeight(dpy, screen) / 2) - (attributes.height / 2));
}

static void
focus(Window window) {
	static Window last = 0;	

	if(window == last || window == root || !window)
		return;

	XSetWindowBorder(dpy, window, cfg.focusbordercol);
	XSetWindowBorder(dpy, last, cfg.bordercol);
	XSetInputFocus(dpy, window, RevertToParent, CurrentTime);
	last = window;
}

static int
changecursor(int type) {
	static Cursor normal = 0, crosshair = 0, fleur = 0;
	if(!normal) {
		normal = XCreateFontCursor(dpy, 68);
		crosshair = XCreateFontCursor(dpy, 32);
		fleur = XCreateFontCursor(dpy, 52);
		XDefineCursor(dpy, root, normal);
	}

	if(type == Normal) {
		XUngrabPointer(dpy, CurrentTime);
		XAllowEvents(dpy, AsyncPointer, CurrentTime); 
	} else if(type == Crosshair) {
		XAllowEvents(dpy, AsyncPointer, CurrentTime);
		if(XGrabPointer(dpy, root, False,
			ButtonPressMask | ButtonReleaseMask | PointerMotionMask,
			GrabModeAsync, GrabModeAsync, None, crosshair, 
			CurrentTime) != GrabSuccess)
			return 1;
	} else if(type == Fleur) {
		XAllowEvents(dpy, AsyncPointer, CurrentTime);
		if(XGrabPointer(dpy, root, False,
			ButtonPressMask | ButtonReleaseMask | PointerMotionMask,
			GrabModeAsync, GrabModeAsync, None, fleur, 
			CurrentTime) != GrabSuccess)
			return 1;
	}

	return 0;
}

static void
runsh(char *script) {
	if(!script || fork() != 0)
		return;
	if(dpy)
		close(ConnectionNumber(dpy));

	setsid();
	execl("/bin/sh", "sh", "-c", script, (char *)0); 
	_exit(1);
}
