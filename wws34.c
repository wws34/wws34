#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <X11/cursorfont.h>
#include <stdio.h>
#include <signal.h>
#include <unistd.h>
#include <sys/types.h>

typedef enum { Spawn, Quit, Kill } Action;

typedef struct {
   unsigned int mod;
   KeySym keysym;
   Action action;
   const char *cmd;
} Key;

#include "config.h"

#define KEYS_COUNT (sizeof(keys) / sizeof(keys[0]))
#define BUTTONMASK (ButtonPressMask | ButtonReleaseMask | PointerMotionMask)
#define CLEANMASK(m) ((m) & ~(numlockmask | LockMask) & (ShiftMask | ControlMask | Mod1Mask | Mod2Mask | Mod3Mask | Mod4Mask | Mod5Mask))

enum { CurNormal, CurResize, CurMove, CurLast };

static int another_wm_running;
static unsigned int numlockmask;
static unsigned int modifiers[4] = { 0, LockMask };
static Cursor cursors[CurLast];
static Atom wmprotocols, wmdelete;

static int on_xerror(Display *dpy, XErrorEvent *e) {
   (void)dpy;
   if (e->error_code == BadAccess)
      another_wm_running = 1;
   return 0;
}

static int on_xerror_runtime(Display *dpy, XErrorEvent *e) {
   char text[256];

   if (e->error_code == BadWindow || e->error_code == BadDrawable || e->error_code == BadMatch)
      return 0;
   XGetErrorText(dpy, e->error_code, text, sizeof(text));
   fprintf(stderr, "wws34: X error: %s (request %u, minor %u)\n", text, e->request_code, e->minor_code);
   return 0;
}

static void spawn(Display *dpy, const char *cmd) {
   pid_t pid = fork();

   if (pid < 0) {
      perror("wws34: fork");
      return;
   }
   if (pid == 0) {
      close(ConnectionNumber(dpy));
      setsid();
      execlp(cmd, cmd, NULL);
      fprintf(stderr, "wws34: cannot exec %s\n", cmd);
      _exit(1);
   }
}

static Window getclient(Display *dpy, Window w) {
   Window root = DefaultRootWindow(dpy), parent, child, *children;
   unsigned int nchildren, mask;
   int rx, ry, wx, wy;

   if (w == PointerRoot) {
      if (!XQueryPointer(dpy, root, &root, &child, &rx, &ry, &wx, &wy, &mask))
         return None;
      w = child;
   }
   if (w == None || w == root)
      return None;
   while (w != root) {
      if (!XQueryTree(dpy, w, &root, &parent, &children, &nchildren))
         return None;
      if (children)
         XFree(children);
      if (parent == root)
         return w;
      if (parent == None || parent == w)
         return None;
      w = parent;
   }
   return None;
}

static void killclient(Display *dpy) {
   Window w;
   int revert, n, supports = 0;
   Atom *protos;

   XGetInputFocus(dpy, &w, &revert);
   if ((w = getclient(dpy, w)) == None)
      return;
   if (XGetWMProtocols(dpy, w, &protos, &n)) {
      for (int i = 0; i < n; i++)
         supports |= protos[i] == wmdelete;
      XFree(protos);
   }
   if (!supports) {
      XKillClient(dpy, w);
   } else {
      XEvent ev = {0};
      ev.xclient.type = ClientMessage;
      ev.xclient.window = w;
      ev.xclient.message_type = wmprotocols;
      ev.xclient.format = 32;
      ev.xclient.data.l[0] = wmdelete;
      ev.xclient.data.l[1] = CurrentTime;
      XSendEvent(dpy, w, False, NoEventMask, &ev);
   }
   XFlush(dpy);
}

static void updatenumlockmask(Display *dpy) {
   XModifierKeymap *map = XGetModifierMapping(dpy);
   KeyCode code = XKeysymToKeycode(dpy, XK_Num_Lock);

   numlockmask = 0;
   if (map) {
      if (code)
         for (int i = 0; i < 8; i++)
            for (int j = 0; j < map->max_keypermod; j++)
               if (map->modifiermap[i * map->max_keypermod + j] == code)
                  numlockmask = 1u << i;
      XFreeModifiermap(map);
   }
   modifiers[2] = numlockmask;
   modifiers[3] = numlockmask | LockMask;
}

static void grabkeys(Display *dpy, Window root) {
   updatenumlockmask(dpy);
   XUngrabKey(dpy, AnyKey, AnyModifier, root);
   for (unsigned int i = 0; i < KEYS_COUNT; i++) {
      KeyCode code = XKeysymToKeycode(dpy, keys[i].keysym);
      if (code)
         for (int j = 0; j < 4; j++)
            XGrabKey(dpy, code, keys[i].mod | modifiers[j], root, True, GrabModeAsync, GrabModeAsync);
   }
   XSync(dpy, False);
}

static void grabbuttons(Display *dpy, Window root) {
   XUngrabButton(dpy, AnyButton, AnyModifier, root);
   for (int i = 0; i < 4; i++) {
      XGrabButton(dpy, Button1, modifiers[i], root, False, BUTTONMASK, GrabModeSync, GrabModeAsync, None, None);
      XGrabButton(dpy, Button1, MODKEY | modifiers[i], root, False, BUTTONMASK, GrabModeAsync, GrabModeAsync, None, None);
      XGrabButton(dpy, Button3, MODKEY | modifiers[i], root, False, BUTTONMASK, GrabModeAsync, GrabModeAsync, None, None);
   }
   XSync(dpy, False);
}

static void createcursors(Display *dpy) {
   static const unsigned int shapes[CurLast] = { XC_left_ptr, XC_sizing, XC_fleur };
   for (int i = 0; i < CurLast; i++)
      cursors[i] = XCreateFontCursor(dpy, shapes[i]);
}

static void freecursors(Display *dpy, Window root) {
   XUndefineCursor(dpy, root);
   for (int i = 0; i < CurLast; i++)
      if (cursors[i])
         XFreeCursor(dpy, cursors[i]);
}

static void moveresize(Display *dpy, Window root, Window w, XEvent *ev, int resize) {
   XWindowAttributes wa;
   Cursor cur = cursors[resize ? CurResize : CurMove];

   if (!XGetWindowAttributes(dpy, w, &wa) ||
       XGrabPointer(dpy, root, False, PointerMotionMask | ButtonReleaseMask,
                    GrabModeAsync, GrabModeAsync, None, cur, CurrentTime) != GrabSuccess) {
      XAllowEvents(dpy, AsyncPointer, CurrentTime);
      return;
   }
   int ox = ev->xbutton.x_root, oy = ev->xbutton.y_root;
   int wx = wa.x, wy = wa.y, ow = wa.width, oh = wa.height;
   unsigned int btn = ev->xbutton.button;
   XEvent e;

   for (;;) {
      XMaskEvent(dpy, PointerMotionMask | ButtonReleaseMask, &e);
      if (e.type == ButtonRelease) {
         if (e.xbutton.button == btn)
            break;
         continue;
      }
      int dx = e.xmotion.x_root - ox, dy = e.xmotion.y_root - oy;
      if (resize) {
         int nw = ow + dx, nh = oh + dy;
         XMoveResizeWindow(dpy, w, wx, wy, nw < 20 ? 20 : nw, nh < 20 ? 20 : nh);
      } else {
         XMoveWindow(dpy, w, wx + dx, wy + dy);
      }
   }
   XUngrabPointer(dpy, CurrentTime);
}

int main(void) {
   Display *dpy = XOpenDisplay(NULL);
   if (!dpy) {
      fprintf(stderr, "wws34: cannot OpenDisplay\n");
      return 1;
   }
   Window root = DefaultRootWindow(dpy);
   XEvent ev;
   int running = 1;

   signal(SIGCHLD, SIG_IGN);
   XSetErrorHandler(on_xerror);
   XSelectInput(dpy, root, SubstructureRedirectMask | SubstructureNotifyMask | ButtonPressMask);
   XSync(dpy, False);
   if (another_wm_running) {
      fprintf(stderr, "wws34: another window manager is running\n");
      XCloseDisplay(dpy);
      return 1;
   }
   XSetErrorHandler(on_xerror_runtime);
   wmprotocols = XInternAtom(dpy, "WM_PROTOCOLS", False);
   wmdelete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
   createcursors(dpy);

   if (cursors[CurNormal])
      XDefineCursor(dpy, root, cursors[CurNormal]);
   grabkeys(dpy, root);
   grabbuttons(dpy, root);

   while (running) {
      XNextEvent(dpy, &ev);
      switch (ev.type) {
      case MapRequest:
         XMapWindow(dpy, ev.xmaprequest.window);
         XSetInputFocus(dpy, ev.xmaprequest.window, RevertToPointerRoot, CurrentTime);
         break;
      case ConfigureRequest: {
         XConfigureRequestEvent *r = &ev.xconfigurerequest;
         XWindowChanges wc = {0};
         wc.x = r->x; wc.y = r->y;
         wc.width = r->width; wc.height = r->height;
         wc.border_width = r->border_width;
         wc.sibling = r->above; wc.stack_mode = r->detail;
         XConfigureWindow(dpy, r->window, r->value_mask, &wc);
         break;
      }
      case MappingNotify:
         XRefreshKeyboardMapping(&ev.xmapping);
         if (ev.xmapping.request == MappingKeyboard || ev.xmapping.request == MappingModifier) {
            grabkeys(dpy, root);
            grabbuttons(dpy, root);
         }
         break;
      case ButtonPress: {
         Window w = ev.xbutton.subwindow;
         unsigned int state = CLEANMASK(ev.xbutton.state);
         if (w == None || (w = getclient(dpy, w)) == None) {
            XAllowEvents(dpy, AsyncPointer, CurrentTime);
            break;
         }
         if (state == CLEANMASK(MODKEY) &&
             (ev.xbutton.button == Button1 || ev.xbutton.button == Button3)) {
            moveresize(dpy, root, w, &ev, ev.xbutton.button == Button3);
            break;
         }
         XSetInputFocus(dpy, w, RevertToPointerRoot, CurrentTime);
         XRaiseWindow(dpy, w);
         XAllowEvents(dpy, ReplayPointer, CurrentTime);
         break;
      }
      case KeyPress:
         for (unsigned int i = 0; i < KEYS_COUNT; i++)
            if (XKeysymToKeycode(dpy, keys[i].keysym) == ev.xkey.keycode &&
                CLEANMASK(keys[i].mod) == CLEANMASK(ev.xkey.state)) {
               switch (keys[i].action) {
               case Spawn: spawn(dpy, keys[i].cmd); break;
               case Quit: running = 0; break;
               case Kill: killclient(dpy); break;
               }
               break;
            }
         break;
      }
   }
   freecursors(dpy, root);
   XCloseDisplay(dpy);
   return 0;
}
