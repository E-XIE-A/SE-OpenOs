/* Every program that is part of the system, and the most it may do, however it is started.
 * P(name, permissions, folder, what it may do there)
 *
 * This is the only list. It counts for the programs inside the kernel and for the ones on the disk:
 * the build puts the SHA-256 of each file for /bin and /apps in perm_known.h, next to the name of its
 * line here, so a program without a line does not compile. A program that is in neither place needs a
 * signature, or runs with the console only (perm_exec.c).
 *
 * A child never gets more than its parent holds. That is why the shell and the windows that start
 * programs hold so much: they hand it on. They do not hold PERM_SYSTEM, except the launcher, because
 * the monitor needs it to stop other programs. */
#define CONSOLE PERM_CONSOLE
#define SCREEN  PERM_SCREEN
#define SPAWN   PERM_SPAWN
#define NETWORK PERM_NETWORK
#define INSPECT PERM_INSPECT
#define R       PERM_FILES_READ
#define W       PERM_FILES_WRITE
#define HAND_ON (PERM_ALL & ~PERM_SYSTEM)

/* start other programs */
P(launcher, PERM_ALL,                          "/", R | W)
P(files,    HAND_ON,                           "/", R | W)
P(terminal, HAND_ON,                           "/", R | W)
P(sh,       HAND_ON,                           "/", R | W)
P(init,     CONSOLE | SPAWN,                   "",  0)
/* windows */
P(editor,   SCREEN | R | W,                    "/", R | W)
P(monitor,  SCREEN | INSPECT | PERM_SYSTEM,    "",  0)
P(settings, SCREEN | R | W,                    "/etc", R | W)
P(notices,  SCREEN | INSPECT,                  "",  0)
P(clock,    SCREEN,                            "",  0)
/* text: read files */
P(cat,      CONSOLE | R,                       "/", R)
P(wc,       CONSOLE | R,                       "/", R)
P(ls,       CONSOLE | R,                       "/", R)
P(find,     CONSOLE | R,                       "/", R)
P(grep,     CONSOLE | R,                       "/", R)
P(head,     CONSOLE | R,                       "/", R)
P(tail,     CONSOLE | R,                       "/", R)
P(sort,     CONSOLE | R,                       "/", R)
P(uniq,     CONSOLE | R,                       "/", R)
P(hexdump,  CONSOLE | R,                       "/", R)
/* text: change files */
P(cp,       CONSOLE | R | W,                   "/", R | W)
P(mv,       CONSOLE | R | W,                   "/", R | W)
P(rm,       CONSOLE | R | W,                   "/", R | W)
P(mkdir,    CONSOLE | R | W,                   "/", R | W)
P(edit,     CONSOLE | R | W,                   "/", R | W)
P(addons,   CONSOLE | R | W,                   "/addons", R | W)
/* text: the network */
P(ping,     CONSOLE | NETWORK,                 "",  0)
P(fetch,    CONSOLE | NETWORK,                 "",  0)
P(serve,    CONSOLE | NETWORK | SPAWN | R,     "/www", R)       /* one copy of itself for each visitor */
P(netstat,  CONSOLE | INSPECT,                 "",  0)
/* text: neither */
P(hello,    CONSOLE,                           "",  0)
P(counter,  CONSOLE,                           "",  0)
P(echo,     CONSOLE,                           "",  0)
P(upper,    CONSOLE,                           "",  0)
P(sleep,    CONSOLE,                           "",  0)
P(date,     CONSOLE,                           "",  0)
P(uptime,   CONSOLE,                           "",  0)
P(calc,     CONSOLE,                           "",  0)
P(lantern,  CONSOLE,                           "",  0)
P(lamps,    CONSOLE,                           "",  0)
P(ps,       CONSOLE | INSPECT,                 "",  0)
P(log,      CONSOLE | INSPECT,                 "",  0)
P(spin,     0,                                 "",  0)
P(service,  0,                                 "",  0)
/* tests: they try to break things, so they get what they need to try */
P(tooltest, CONSOLE,                           "",  0)
P(ipctest,  CONSOLE | SPAWN | INSPECT,         "",  0)
P(bench,    CONSOLE | SPAWN | R | W,           "/", R | W)     /* it starts itself and writes one file */
P(fstest,   CONSOLE | SPAWN | R | W,           "/", R | W)
P(apptest,  HAND_ON,                           "/", R | W)     /* it checks that it cannot stop strangers */
P(nettest,  CONSOLE | NETWORK | SPAWN | INSPECT, "", 0)
P(lab_work, CONSOLE | SPAWN | R | W,           "/", R | W)     /* the virtual laboratory */
P(lab_net,  CONSOLE | NETWORK | SPAWN,         "",  0)
P(lab_rights, PERM_ALL,                        "/", R | W)     /* it is always started with less */
P(probe,    PERM_ALL,                          "/", R | W)
P(permtest, PERM_ALL,                          "/", R | W)

#undef CONSOLE
#undef SCREEN
#undef SPAWN
#undef NETWORK
#undef INSPECT
#undef R
#undef W
#undef HAND_ON
#undef P
