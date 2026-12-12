#define MODKEY Mod4Mask

static const Key keys[] = {
   { MODKEY,           XK_Return, Spawn, "xterm"     },
   { MODKEY,           XK_d,      Spawn, "dmenu_run" },
   { MODKEY|ShiftMask, XK_e,      Quit,  NULL        },
   { MODKEY,           XK_q,      Kill,  NULL        },
};
