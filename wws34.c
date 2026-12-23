#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/keysym.h>
#include <X11/cursorfont.h>
#include <signal.h>
#include <stdio.h>
#include <unistd.h>

typedef enum { Spawn, Quit, Kill } Action;

typedef struct {
   unsigned int mod;
   KeySym keysym;
   Action action;
   const char *cmd;
} Key;

#include "config.h"

#define BUTTONS (ButtonPressMask | ButtonReleaseMask | PointerMotionMask)
#define NKEYS (sizeof(keys) / sizeof(keys[0]))
#define MODS  (ShiftMask | ControlMask | Mod1Mask | Mod2Mask | Mod3Mask | Mod4Mask | Mod5Mask)

static Display *dpy;
static Window root;
static unsigned int numlock;
static int started;

static unsigned int clean(unsigned int state) {
   return state & MODS & ~numlock;
}

static int onerror(Display *d, XErrorEvent *e) {
   char text[128];

   if (!started) {
      fprintf(stderr, "wws34: another window manager is running\n");
      _exit(1);
   }
   if (e->error_code != BadWindow && e->error_code != BadDrawable && e->error_code != BadMatch) {
      XGetErrorText(d, e->error_code, text, sizeof(text));
      fprintf(stderr, "wws34: X error: %s\n", text);
   }
   return 0;
}

static void findnumlock(void) {
   XModifierKeymap *map = XGetModifierMapping(dpy);
   KeyCode code = XKeysymToKeycode(dpy, XK_Num_Lock);

   numlock = 0;
   for (int i = 0; code && i < 8 * map->max_keypermod; i++)
      if (map->modifiermap[i] == code)
         numlock = 1 << (i / map->max_keypermod);
   XFreeModifiermap(map);
}

static void grab(void) {
   findnumlock();
   unsigned int locks[] = { 0, LockMask, numlock, numlock | LockMask };

   XUngrabKey(dpy, AnyKey, AnyModifier, root);
   XUngrabButton(dpy, AnyButton, AnyModifier, root);

   for (int j = 0; j < 4; j++) {
      for (unsigned int i = 0; i < NKEYS; i++) {
         KeyCode code = XKeysymToKeycode(dpy, keys[i].keysym);
         if (code)
            XGrabKey(dpy, code, keys[i].mod | locks[j], root, True, GrabModeAsync, GrabModeAsync);
      }

      XGrabButton(dpy, Button1, locks[j], root, False, BUTTONS, GrabModeSync, GrabModeAsync, None, None);
      XGrabButton(dpy, Button1, MODKEY | locks[j], root, False, BUTTONS, GrabModeAsync, GrabModeAsync, None, None);
      XGrabButton(dpy, Button3, MODKEY | locks[j], root, False, BUTTONS, GrabModeAsync, GrabModeAsync, None, None);
}}

static void setname(void) {
   Window w = XCreateSimpleWindow(dpy, root, 0, 0, 1, 1, 0, 0, 0);
   Atom check = XInternAtom(dpy, "_NET_SUPPORTING_WM_CHECK", False);
   Atom name = XInternAtom(dpy, "_NET_WM_NAME", False);
   Atom utf8 = XInternAtom(dpy, "UTF8_STRING", False);

   XChangeProperty(dpy, root, check, XA_WINDOW, 32, PropModeReplace, (unsigned char *)&w, 1);
   XChangeProperty(dpy, w, check, XA_WINDOW, 32, PropModeReplace, (unsigned char *)&w, 1);
   XChangeProperty(dpy, w, name, utf8, 8, PropModeReplace, (unsigned char *)"wws34", 5);
}

static void spawn(const char *cmd) {
   if (fork() == 0) {
      close(ConnectionNumber(dpy));
      setsid();
      signal(SIGCHLD, SIG_DFL);
      execlp(cmd, cmd, (char *)NULL);
      perror(cmd);
      _exit(1);
}}

static void killclient(void) {
   Window w, r, parent, *list;
   unsigned int n, mask;
   int revert, count, x, polite = 0;
   Atom *protos;

   XGetInputFocus(dpy, &w, &revert);
   if (w == PointerRoot)
      XQueryPointer(dpy, root, &r, &w, &x, &x, &x, &x, &mask);

   while (w != None && w != root) {
      if (!XQueryTree(dpy, w, &r, &parent, &list, &n))
         return;
      if (list)
         XFree(list);
      if (parent == root)
         break;
      w = parent;
   }
   if (w == None || w == root)
      return;

   Atom wmdelete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
   if (XGetWMProtocols(dpy, w, &protos, &count)) {
      for (int i = 0; i < count; i++)
         polite |= protos[i] == wmdelete;
      XFree(protos);
   }
   if (!polite) {
      XKillClient(dpy, w);
      return;
   }

   XEvent ev = {0};
   ev.xclient.type = ClientMessage;
   ev.xclient.window = w;
   ev.xclient.message_type = XInternAtom(dpy, "WM_PROTOCOLS", False);
   ev.xclient.format = 32;
   ev.xclient.data.l[0] = wmdelete;
   ev.xclient.data.l[1] = CurrentTime;
   XSendEvent(dpy, w, False, NoEventMask, &ev);
}

static void drag(XButtonEvent start, Cursor cursor) {
   Window w = start.subwindow;
   XWindowAttributes a;
   XEvent e;

   if (!XGetWindowAttributes(dpy, w, &a) ||
       XGrabPointer(dpy, root, False, PointerMotionMask | ButtonReleaseMask,
                    GrabModeAsync, GrabModeAsync, None, cursor, CurrentTime) != GrabSuccess)
      return;

   for (;;) {
      XMaskEvent(dpy, PointerMotionMask | ButtonReleaseMask, &e);
      if (e.type == ButtonRelease) {
         if (e.xbutton.button == start.button)
            break;
         continue;
      }

      int dx = e.xmotion.x_root - start.x_root;
      int dy = e.xmotion.y_root - start.y_root;
      if (start.button == Button1)
         XMoveWindow(dpy, w, a.x + dx, a.y + dy);
      else
         XResizeWindow(dpy, w, a.width + dx < 20 ? 20 : a.width + dx,
                               a.height + dy < 20 ? 20 : a.height + dy);
   }
   XUngrabPointer(dpy, CurrentTime);
}

int main(void) {
   XEvent ev;
   int running = 1;

   if (!(dpy = XOpenDisplay(NULL))) {
      fprintf(stderr, "wws34: cannot open display\n");
      return 1;
   }
   root = DefaultRootWindow(dpy);
   signal(SIGCHLD, SIG_IGN);

   XSetErrorHandler(onerror);
   XSelectInput(dpy, root, SubstructureRedirectMask | ButtonPressMask);
   XSync(dpy, False);
   started = 1;

   XDefineCursor(dpy, root, XCreateFontCursor(dpy, XC_left_ptr));
   Cursor move = XCreateFontCursor(dpy, XC_fleur);
   Cursor resize = XCreateFontCursor(dpy, XC_sizing);
   grab();
   setname();

   while (running) {
      XNextEvent(dpy, &ev);
      switch (ev.type) {

      case MapRequest:
         XMapWindow(dpy, ev.xmaprequest.window);
         XSetInputFocus(dpy, ev.xmaprequest.window, RevertToPointerRoot, CurrentTime);
         break;

      case ConfigureRequest: {
         XConfigureRequestEvent *r = &ev.xconfigurerequest;
         XWindowChanges wc = { r->x, r->y, r->width, r->height,
                               r->border_width, r->above, r->detail };
         XConfigureWindow(dpy, r->window, r->value_mask, &wc);
         break;
      }

      case MappingNotify:
         XRefreshKeyboardMapping(&ev.xmapping);
         if (ev.xmapping.request != MappingPointer)
            grab();
         break;

      case ButtonPress: {
         XButtonEvent b = ev.xbutton;

         if (b.subwindow) {
            XSetInputFocus(dpy, b.subwindow, RevertToPointerRoot, CurrentTime);
            XRaiseWindow(dpy, b.subwindow);
         }

         if (b.subwindow && clean(b.state) == MODKEY &&
             (b.button == Button1 || b.button == Button3))
            drag(b, b.button == Button1 ? move : resize);
         else
            XAllowEvents(dpy, ReplayPointer, CurrentTime);
         break;
      }

      case KeyPress:
         for (unsigned int i = 0; i < NKEYS; i++) {
            if (XKeysymToKeycode(dpy, keys[i].keysym) != ev.xkey.keycode ||
                clean(keys[i].mod) != clean(ev.xkey.state))
               continue;

            if (keys[i].action == Spawn)
               spawn(keys[i].cmd);
            else if (keys[i].action == Kill)
               killclient();
            else
               running = 0;
            break;
         }
         break;
   }}

   XDeleteProperty(dpy, root, XInternAtom(dpy, "_NET_SUPPORTING_WM_CHECK", False));
   XUndefineCursor(dpy, root);
   XCloseDisplay(dpy);
   return 0;
}
