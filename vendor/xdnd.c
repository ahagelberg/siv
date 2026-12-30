// vendor/xdnd.c — drag-and-drop (XDND) support for the viewer window.
//
// The UI toolkit has no file-drop API, so the app adds XDND support itself:
//
//  * Native-X11 drag sources look for an XdndAware window under the pointer, so an
//    invisible InputOnly child window (selecting no events, so pointer input still
//    reaches the toolkit window) carries XdndAware and is the drop target.
//
//  * KWin's Wayland-to-X drag bridge targets the managed top-level window itself.
//    XdndAware is set on that window too, and the toolkit's xcb event reads are
//    interposed (xcb_poll_for_event below) so the XdndEnter/Position/Drop client
//    messages sent to it are handled here instead of being lost in the toolkit.

#define _GNU_SOURCE
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <xcb/xcb.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static Display *dpy = NULL;
static Window app_win = 0;   // the toolkit's top-level window
static Window drop_win = 0;  // our InputOnly child that carries XdndAware (native X11 sources)
static Atom a_aware, a_enter, a_position, a_status, a_drop, a_leave, a_finished;
static Atom a_selection, a_action, a_action_copy, a_uri_list, a_sel_prop, a_net_wm_pid;
static Window src_win = 0;        // native source (talks to drop_win)
static int offers_ok = 0;
static int last_w = -1, last_h = -1;
static char pending_path[4096];
static int has_pending = 0;

// Bridge path (KWin Wayland-to-X): messages arrive on the toolkit's connection.
static Window bridge_src = 0;
static int bridge_offers = 0;
static int bridge_drop_pending = 0;

static int has_pid(Display *d, Window w, pid_t pid) {
    Atom type; int fmt; unsigned long n = 0, after = 0; unsigned char *data = NULL;
    int match = 0;
    if (XGetWindowProperty(d, w, a_net_wm_pid, 0, 1, False, XA_CARDINAL, &type, &fmt, &n, &after, &data) == Success && data) {
        if (fmt == 32 && n >= 1 && (pid_t)(*(long *)data) == pid) match = 1;
        XFree(data);
    }
    return match;
}

static Window find_win(Display *d, Window w, pid_t pid, Window skip, int depth) {
    if (w != skip && has_pid(d, w, pid)) return w;
    if (depth <= 0) return 0;
    Window root, parent, *kids = NULL; unsigned int n = 0, i;
    Window found = 0;
    if (XQueryTree(d, w, &root, &parent, &kids, &n)) {
        for (i = 0; i < n && !found; i++) found = find_win(d, kids[i], pid, skip, depth - 1);
        if (kids) XFree(kids);
    }
    return found;
}

static void send_status(Window target, Window src, int accept) {
    XEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.xclient.type = ClientMessage;
    ev.xclient.window = src;
    ev.xclient.message_type = a_status;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = (long)target;
    ev.xclient.data.l[1] = accept ? (1L << 0) : 0L;
    ev.xclient.data.l[2] = 0; ev.xclient.data.l[3] = 0;
    ev.xclient.data.l[4] = accept ? (long)a_action_copy : 0L;
    XSendEvent(dpy, src, False, NoEventMask, &ev);
    XFlush(dpy);
}

static void send_finished(Window target, Window src) {
    XEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.xclient.type = ClientMessage;
    ev.xclient.window = src;
    ev.xclient.message_type = a_finished;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = (long)target;
    ev.xclient.data.l[1] = 1L;
    ev.xclient.data.l[2] = (long)a_action_copy;
    XSendEvent(dpy, src, False, NoEventMask, &ev);
    XFlush(dpy);
}

// A source's XdndEnter announces the offered types: bit 0 of the second word means
// "more than three types" (they are in the XdndTypeList property); otherwise the
// three atoms follow in the message itself.
static int enter_offers_uris(unsigned long d1, unsigned long d2, unsigned long d3, unsigned long d4) {
    if ((d1 & 1UL) != 0UL) return 1;
    return (Atom)d2 == a_uri_list || (Atom)d3 == a_uri_list || (Atom)d4 == a_uri_list;
}

int siv_xdnd_init(void) {
    if (drop_win != 0) return 1;
    if (dpy == NULL) {
        dpy = XOpenDisplay(NULL);
        if (dpy == NULL) return 0;
        a_aware = XInternAtom(dpy, "XdndAware", False);
        a_enter = XInternAtom(dpy, "XdndEnter", False);
        a_position = XInternAtom(dpy, "XdndPosition", False);
        a_status = XInternAtom(dpy, "XdndStatus", False);
        a_drop = XInternAtom(dpy, "XdndDrop", False);
        a_leave = XInternAtom(dpy, "XdndLeave", False);
        a_finished = XInternAtom(dpy, "XdndFinished", False);
        a_selection = XInternAtom(dpy, "XdndSelection", False);
        a_action = XInternAtom(dpy, "XdndActionCopy", False);
        a_action_copy = a_action;
        a_uri_list = XInternAtom(dpy, "text/uri-list", False);
        a_sel_prop = XInternAtom(dpy, "SIV_XDND_SELECTION", False);
        a_net_wm_pid = XInternAtom(dpy, "_NET_WM_PID", False);
    }
    if (app_win == 0) {
        app_win = find_win(dpy, DefaultRootWindow(dpy), getpid(), 0, 6);
        if (app_win == 0) return 0;
    }
    // The top-level window carries XdndAware too: KWin's Wayland drag bridge targets
    // the managed window itself and ignores child windows.
    long version = 5;
    XChangeProperty(dpy, app_win, a_aware, XA_ATOM, 32, PropModeReplace, (unsigned char *)&version, 1);
    Atom action = a_action_copy;
    XChangeProperty(dpy, app_win, a_action, XA_ATOM, 32, PropModeReplace, (unsigned char *)&action, 1);
    XWindowAttributes wa;
    if (!XGetWindowAttributes(dpy, app_win, &wa)) return 0;
    XSetWindowAttributes swa;
    swa.event_mask = 0;
    swa.override_redirect = True;
    drop_win = XCreateWindow(dpy, app_win, 0, 0, (unsigned)(wa.width > 0 ? wa.width : 1), (unsigned)(wa.height > 0 ? wa.height : 1),
                             0, 0, InputOnly, CopyFromParent, CWEventMask | CWOverrideRedirect, &swa);
    if (drop_win == 0) return 0;
    XChangeProperty(dpy, drop_win, a_aware, XA_ATOM, 32, PropModeReplace, (unsigned char *)&version, 1);
    XChangeProperty(dpy, drop_win, a_action, XA_ATOM, 32, PropModeReplace, (unsigned char *)&action, 1);
    XMapWindow(dpy, drop_win);
    XFlush(dpy);
    last_w = wa.width; last_h = wa.height;
    return 1;
}

static int hexval(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// First file URI of a text/uri-list payload, percent-decoded, into out.
static int first_uri_path(const char *data, int len, char *out, int cap) {
    int i = 0;
    while (i < len) {
        int line = i;
        while (line < len && data[line] != '\n' && data[line] != '\r') line++;
        if (line - i >= 7 && strncmp(data + i, "file://", 7) == 0) {
            int p = i + 7;
            int o = 0;
            if (p < line && data[p] != '/') {
                // file://host/path — skip the host up to the next '/'
                while (p < line && data[p] != '/') p++;
            }
            while (p < line && o < cap - 1) {
                if (data[p] == '%' && p + 2 < line) {
                    int h = hexval((unsigned char)data[p + 1]);
                    int l = hexval((unsigned char)data[p + 2]);
                    if (h >= 0 && l >= 0) {
                        out[o++] = (char)(h * 16 + l);
                        p += 3;
                        continue;
                    }
                }
                out[o++] = data[p++];
            }
            out[o] = 0;
            return o;
        }
        i = line + 1;
        while (i < len && (data[i] == '\n' || data[i] == '\r')) i++;
    }
    return 0;
}

// Handles one XDND client message addressed to the top-level window (KWin's bridge).
static void bridge_message(uint32_t mtype, unsigned long d0, unsigned long d1, unsigned long d2, unsigned long d3, unsigned long d4) {
    if (mtype == (uint32_t)a_enter) {
        bridge_src = (Window)d0;
        bridge_offers = enter_offers_uris(d1, d2, d3, d4);
    } else if (mtype == (uint32_t)a_position) {
        if (bridge_src == 0) bridge_src = (Window)d0;
        send_status(app_win, bridge_src, bridge_offers);
    } else if (mtype == (uint32_t)a_drop) {
        if (bridge_src == 0) bridge_src = (Window)d0;
        Time ts = (Time)d2;
        // The source writes the data into a property on the target window itself; the
        // SelectionNotify goes to the toolkit's connection (ignored there), so the
        // property is polled in siv_xdnd_poll instead.
        XConvertSelection(dpy, a_selection, a_uri_list, a_sel_prop, app_win, ts);
        XFlush(dpy);
        bridge_drop_pending = 1;
    } else if (mtype == (uint32_t)a_leave) {
        bridge_src = 0;
        bridge_offers = 0;
    }
}

typedef xcb_generic_event_t *(*siv_xcb_poll_fn)(xcb_connection_t *);

// Interposes the toolkit's xcb event reads (same binary): XDND messages that arrive on
// the toolkit window are answered here and not handed to the toolkit.
xcb_generic_event_t *xcb_poll_for_event(xcb_connection_t *c) {
    static siv_xcb_poll_fn real_fn = NULL;
    if (real_fn == NULL) real_fn = (siv_xcb_poll_fn)dlsym(RTLD_NEXT, "xcb_poll_for_event");
    if (real_fn == NULL) return NULL;
    if (app_win == 0 || dpy == NULL) return real_fn(c);
    for (;;) {
        xcb_generic_event_t *ev = real_fn(c);
        if (ev == NULL) return NULL;
        if ((ev->response_type & 0x7fu) == XCB_CLIENT_MESSAGE) {
            xcb_client_message_event_t *cm = (xcb_client_message_event_t *)ev;
            if ((Window)cm->window == app_win
                && (cm->type == (uint32_t)a_enter || cm->type == (uint32_t)a_position
                    || cm->type == (uint32_t)a_drop || cm->type == (uint32_t)a_leave)) {
                bridge_message(cm->type, cm->data.data32[0], cm->data.data32[1], cm->data.data32[2],
                               cm->data.data32[3], cm->data.data32[4]);
                free(ev);
                continue;
            }
        }
        return ev;
    }
}

int siv_xdnd_poll(char *out, int cap) {
    if (drop_win == 0) return 0;
    XWindowAttributes wa;
    if (XGetWindowAttributes(dpy, app_win, &wa)) {
        if (wa.width != last_w || wa.height != last_h) {
            unsigned w = (unsigned)(wa.width > 0 ? wa.width : 1);
            unsigned h = (unsigned)(wa.height > 0 ? wa.height : 1);
            XMoveResizeWindow(dpy, drop_win, 0, 0, w, h);
            last_w = wa.width; last_h = wa.height;
            XFlush(dpy);
        }
    }
    // Completed conversion for the bridge path: the data sits on a property of the
    // top-level window, written by the drag source.
    if (bridge_drop_pending) {
        Atom type; int fmt; unsigned long n = 0, after = 0; unsigned char *data = NULL;
        if (XGetWindowProperty(dpy, app_win, a_sel_prop, 0, 262144, True, AnyPropertyType, &type, &fmt, &n, &after, &data) == Success && data) {
            int got = first_uri_path((const char *)data, (int)n, pending_path, (int)sizeof pending_path);
            if (got > 0) has_pending = 1;
            XFree(data);
            if (bridge_src != 0) send_finished(app_win, bridge_src);
            bridge_src = 0;
            bridge_drop_pending = 0;
        }
    }
    while (XPending(dpy) > 0) {
        XEvent ev;
        XNextEvent(dpy, &ev);
        if (ev.type == ClientMessage) {
            if (ev.xclient.message_type == a_enter) {
                src_win = (Window)ev.xclient.data.l[0];
                offers_ok = enter_offers_uris((unsigned long)ev.xclient.data.l[1], (unsigned long)ev.xclient.data.l[2],
                                              (unsigned long)ev.xclient.data.l[3], (unsigned long)ev.xclient.data.l[4]);
            } else if (ev.xclient.message_type == a_position) {
                if (src_win == 0) src_win = (Window)ev.xclient.data.l[0];
                send_status(drop_win, src_win, offers_ok);
            } else if (ev.xclient.message_type == a_drop) {
                if (src_win == 0) src_win = (Window)ev.xclient.data.l[0];
                Time ts = (Time)ev.xclient.data.l[2];
                XConvertSelection(dpy, a_selection, a_uri_list, a_sel_prop, drop_win, ts);
                XFlush(dpy);
            } else if (ev.xclient.message_type == a_leave) {
                src_win = 0;
            }
        } else if (ev.type == SelectionNotify) {
            if (ev.xselection.requestor == drop_win && ev.xselection.selection == a_selection) {
                if (ev.xselection.property != None) {
                    Atom type; int fmt; unsigned long n = 0, after = 0; unsigned char *data = NULL;
                    if (XGetWindowProperty(dpy, drop_win, a_sel_prop, 0, 262144, True, AnyPropertyType, &type, &fmt, &n, &after, &data) == Success && data) {
                        int got = first_uri_path((const char *)data, (int)n, pending_path, (int)sizeof pending_path);
                        if (got > 0) has_pending = 1;
                        XFree(data);
                    }
                }
                if (src_win != 0) send_finished(drop_win, src_win);
                src_win = 0;
            }
        }
    }
    if (has_pending) {
        int n = (int)strlen(pending_path);
        if (n > cap - 1) n = cap - 1;
        memcpy(out, pending_path, (size_t)n);
        out[n] = 0;
        has_pending = 0;
        return n;
    }
    return 0;
}
