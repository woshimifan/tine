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
#include <sys/socket.h>
#include <sys/un.h>
#include <signal.h>
#include <poll.h>
#include <ctype.h>

static struct {
	int sloppyinput, sloppyraise, borderwidth;
	unsigned long bordercol, focusbordercol, sweepbgcol;
	char *m1, *m2, *m3, *bm3, *bm2, *bm1;
} cfg = { .bordercol = -1, .focusbordercol = -1, .sweepbgcol = -1,
	.sloppyinput = 0, .sloppyraise = 0, .borderwidth = 0,
	.m1 = 0, .m2 = 0, .m3 = 0, .bm1 = 0, .bm2 = 0, .bm3 = 0};

static Display *dpy;
static Window root, entered, focused;
static int screen;

static void handlexevent(XEvent *ev);
static void maprequest(XEvent *ev, int x, int y, int w, int h);
static void notifyenter(XEvent *ev);
static void buttonpress(XEvent *ev);
static void buttonrelease(XEvent *ev);

static void handletineevent(int fd);
static void sweep(char *after, Window win);
static Window pick(void);
static void move(Window w, int sx, int sy);
static unsigned long takecol(char *str);

static void center(Window w);
static void focus(Window w);

static int changecursor(int type); enum { Normal, Crosshair, Fleur };

static pid_t runsh(char *script);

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
	int xfd = ConnectionNumber(dpy);
	int sockfd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0);
	struct sockaddr_un a = {.sun_family = AF_UNIX, .sun_path = "/tmp/tine"};

	unlink("/tmp/tine");
	bind(sockfd, (struct sockaddr *)&a, sizeof(a));
	listen(sockfd, 5);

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
		handletineevent(sockfd);
		XFlush(dpy);		
	
		poll((struct pollfd[2]){
			{.fd = xfd, .events = POLLIN},
			{.fd = sockfd, .events = POLLIN}}, 2, -1);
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
			case ButtonRelease:	buttonrelease(ev); 	break;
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

	if((ev->xcrossing.state & Button1Mask) && cfg.bm1)
		runsh(cfg.bm1);
	else if((ev->xcrossing.state & Button2Mask) && cfg.bm2)
		runsh(cfg.bm2);
	else if((ev->xcrossing.state & Button3Mask) && cfg.bm3)
		runsh(cfg.bm3);
}

static void
buttonpress(XEvent *ev) {
	if(ev->xbutton.subwindow != 0) {	
		focus(ev->xbutton.subwindow);
		XRaiseWindow(dpy, ev->xbutton.subwindow);
		XAllowEvents(dpy, ReplayPointer, ev->xbutton.time);
		return;
	}

	XAllowEvents(dpy, AsyncPointer, ev->xbutton.time);
}

static void 
buttonrelease(XEvent *ev) {
	switch(ev->xbutton.button) {
		case Button1:   runsh(cfg.m1);      break;
		case Button2:   runsh(cfg.m2);      break;
		case Button3:   runsh(cfg.m3);      break;
	}
}

static void
handletineevent(int fd) {
	int in = accept(fd, 0, 0);
	if(in < 0) return;	

	static char buf[4096];
	int len = read(in, buf, sizeof(buf) - 1);
	if(len <= 0) { close(in); return; };
	
	while(len > 0 && isspace(buf[len - 1])) len--;
	buf[len] = '\0';

	char *arg = strchr(buf, ' ');
	if(arg) {
		*arg = '\0';
		arg++;
	};

	if(!strcmp(buf, "die")) exit(0);
	else if(!strcmp(buf, "pick")) dprintf(in, "%lu\n", pick());
	else if(!strcmp(buf, "lastfocused")) dprintf(in, "%lu\n", focused);	
	else if(!strcmp(buf, "lastentered")) dprintf(in, "%lu\n", entered);	

	else if(!arg) {close(in); return;}
	else if(!strcmp(buf, "m1")) {free(cfg.m1); cfg.m1 = strdup(arg);}
	else if(!strcmp(buf, "m2")) {free(cfg.m2); cfg.m2 = strdup(arg);}
	else if(!strcmp(buf,"m3")) {free(cfg.m3); cfg.m3 = strdup(arg);}
	else if(!strcmp(buf, "kill")) XDestroyWindow(dpy, strtoul(arg, 0, 10));
	else if(!strcmp(buf, "hide")) XUnmapWindow(dpy, strtoul(arg, 0, 10));
	else if(!strcmp(buf, "move")) move(strtoul(arg, 0, 10), -1, -1);
	else if(!strcmp(buf,"sweep")) {close(in); sweep(arg, 0); return;}
	else if(!strcmp(buf, "unhide")) XMapWindow(dpy, strtoul(arg, 0, 10));
	else if(!strcmp(buf, "reshape")) {
		XWindowAttributes a;
		if(!XGetWindowAttributes(dpy, strtoul(arg, 0, 10), &a))
			{close(in); return;};
			sweep(0, strtoul(arg, 0, 10));
	} else if(!strcmp(buf, "enterm1")) 
		{free(cfg.bm1); cfg.bm1 = strdup(arg);}
	else if(!strcmp(buf, "enterm2"))
		{free(cfg.bm2); cfg.bm2 = strdup(arg);}
	else if(!strcmp(buf, "enterm3")) 
		{free(cfg.bm3); cfg.bm3 = strdup(arg);}
	else if(!strcmp(buf, "borderwidth")) cfg.borderwidth = atoi(arg); 
	else if(!strcmp(buf,"sloppyinput")) {
		if(!strcmp(arg, "true")) cfg.sloppyinput = 1;
		else if(!strcmp(arg, "false")) cfg.sloppyinput = 0;
	} else if(!strcmp(buf, "sloppyraise")) {
		if(!strcmp(arg, "true")) cfg.sloppyraise = 1;
		else if(!strcmp(arg, "false")) cfg.sloppyraise = 0;
	} else if(!strcmp(buf, "bordercol")) cfg.bordercol = takecol(arg);
	else if(!strcmp(buf,"sweepbgcol")) cfg.sweepbgcol = takecol(arg);
	else if(!strcmp(buf, "focusbordercol")) 
		cfg.focusbordercol = takecol(arg);

	close(in);
}

static void
sweep(char *after, Window win) {
	if(changecursor(Crosshair))
		return;
	
	if(win) XUnmapWindow(dpy, win);	

	int sweeping = 0, x, y, w, h, sx, sy;
	
	Window sweepbox = XCreateSimpleWindow(dpy, root,
			0, 0, 1, 1, 0, 0, cfg.sweepbgcol);
	
	pid_t pid = runsh(after);	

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

	if(w < 20 || h < 20) {
		if(pid > 0) kill(-pid, SIGTERM);
		XMapWindow(dpy, win);
		goto die;
	}

	if(win) {
		maprequest(&(XEvent){.xmaprequest.window=win},x,y,w,h);
		goto die;
	}

	for(;;) {
		XMaskEvent(dpy, SubstructureRedirectMask 
				| ButtonPressMask, &ev);

		if(ev.type == ButtonPress) {
			if(pid > 0) kill(-pid, SIGTERM);	
			break;
		} else if(ev.type == MapRequest && 
				ev.xmaprequest.window != sweepbox) {
			maprequest(&ev, x, y, w, h);
			break;
		}
	}

die:
	changecursor(Normal);
	XDestroyWindow(dpy, sweepbox);
}

static Window
pick(void) {
	if(changecursor(Crosshair))
		return 0; 
	
	XEvent ev;
	XMaskEvent(dpy, ButtonPressMask, &ev);
	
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
	if(window == focused || window == root || !window)
		return;

	XSetWindowBorder(dpy, window, cfg.focusbordercol);
	XSetWindowBorder(dpy, focused, cfg.bordercol);
	XSetInputFocus(dpy, window, RevertToParent, CurrentTime);
	focused = window;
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

static pid_t
runsh(char *script) {
	pid_t pid = -1;
	if(script && (pid = fork()) == 0) {
		if(dpy) close(ConnectionNumber(dpy));

		setsid();
		execl("/bin/sh", "sh", "-c", script, (char *)0); 
		_exit(1);
	}

	return pid;
}
