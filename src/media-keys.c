/*************************************************************************/
/* Copyright (C) 2026 hmtheboy154 <buingoc67@gmail.com>                  */
/*                                                                       */
/* This program is free software: you can redistribute it and/or modify  */
/* it under the terms of the GNU General Public License as published by  */
/* the Free Software Foundation, either version 3 of the License, or     */
/* (at your option) any later version.                                   */
/*                                                                       */
/* This program is distributed in the hope that it will be useful,       */
/* but WITHOUT ANY WARRANTY; without even the implied warranty of        */
/* MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the         */
/* GNU General Public License for more details.                          */
/*                                                                       */
/* You should have received a copy of the GNU General Public License     */
/* along with this program.  If not, see <http://www.gnu.org/licenses/>. */
/*************************************************************************/

#include "media-keys.h"

#include <string.h>

#include "player-entry.h"

#ifdef GDK_WINDOWING_X11
#include <gdk/gdkx.h>
#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <X11/XF86keysym.h>
#include <X11/extensions/XInput2.h>
#endif

/*
 * Media keys.
 *
 * The session daemon forwards the multimedia keys to the player that
 * appeared last, which is rarely the one the user chose to control.
 * While at least one MPRIS player is present (and the preference is
 * enabled), we take passive XInput2 grabs on X11 so core delivery to
 * the session daemon is suspended and route the keys to the selected
 * player. When no players remain or the applet goes away, the grabs
 * are released so the session daemon receives keys again. On Wayland
 * (or any non-X11 display) this is a no-op.
 */
static GSList *applet_media_key_instances = NULL;

#ifdef GDK_WINDOWING_X11
typedef struct {
	KeySym       keysym;
	const gchar *method;
	gboolean     ignore_repeat;
} McMediaKeyDef;

typedef struct {
	KeyCode keycode;
	guint   def_index;
} McGrabbedKey;

static const McMediaKeyDef applet_media_keys[] = {
	{ XF86XK_AudioPlay,  "PlayPause", TRUE  },
	{ XF86XK_AudioPause, "Pause",     TRUE  },
	{ XF86XK_AudioStop,  "Stop",      TRUE  },
	{ XF86XK_AudioNext,  "Next",      FALSE },
	{ XF86XK_AudioPrev,  "Previous",  FALSE },
};

static int      applet_xi_opcode           = -1;
static gboolean applet_xi_checked          = FALSE;
static gboolean applet_xi_ready            = FALSE;
static gboolean applet_xi_active           = FALSE;
static gulong   applet_keymap_handler_id   = 0;
static GArray  *applet_xi_grabbed          = NULL; /* element: McGrabbedKey */
static guint    applet_xi_masks[8];
static guint    applet_xi_n_masks          = 0;

static void applet_media_keys_take_grabs    (GdkDisplay *gdk_display);
static void applet_media_keys_release_grabs (GdkDisplay *gdk_display);

static guint
applet_find_modifier_mask (Display *xdisplay, KeySym keysym)
{
	XModifierKeymap *modmap;
	KeyCode keycode;
	guint mask = 0;
	int mod, idx;

	keycode = XKeysymToKeycode (xdisplay, keysym);
	if (keycode == 0)
		return 0;

	modmap = XGetModifierMapping (xdisplay);
	if (modmap == NULL)
		return 0;

	for (mod = 0; mod < 8 && mask == 0; mod++) {
		for (idx = 0; idx < modmap->max_keypermod; idx++) {
			if (modmap->modifiermap[mod * modmap->max_keypermod + idx] == keycode) {
				mask = (guint) (1U << mod);
				break;
			}
		}
	}

	XFreeModifiermap (modmap);
	return mask;
}

static void
applet_compute_ignored_masks (Display *xdisplay)
{
	guint lock_masks[3];
	guint n_locks = 0;
	guint num_mask, scroll_mask;
	guint combo, bit;

	lock_masks[n_locks++] = LockMask;

	num_mask = applet_find_modifier_mask (xdisplay, XK_Num_Lock);
	if (num_mask != 0 && num_mask != LockMask)
		lock_masks[n_locks++] = num_mask;

	scroll_mask = applet_find_modifier_mask (xdisplay, XK_Scroll_Lock);
	if (scroll_mask != 0 && scroll_mask != LockMask && scroll_mask != num_mask)
		lock_masks[n_locks++] = scroll_mask;

	applet_xi_n_masks = 0;
	for (combo = 0; combo < (1U << n_locks); combo++) {
		guint m = 0;

		for (bit = 0; bit < n_locks; bit++) {
			if (combo & (1U << bit))
				m |= lock_masks[bit];
		}
		applet_xi_masks[applet_xi_n_masks++] = m;
	}
}

static MultimediaControlApplet *
applet_media_keys_target (void)
{
	GSList *l;

	for (l = applet_media_key_instances; l != NULL; l = l->next) {
		MultimediaControlApplet *inst = l->data;

		if (inst->grab_media_keys &&
		    inst->selected != NULL &&
		    inst->selected->player != NULL)
			return inst;
	}

	return NULL;
}

static gboolean
applet_media_key_find (KeyCode keycode, guint *def_index_out)
{
	guint i;

	if (applet_xi_grabbed == NULL || keycode == 0)
		return FALSE;

	for (i = 0; i < applet_xi_grabbed->len; i++) {
		McGrabbedKey *k = &g_array_index (applet_xi_grabbed, McGrabbedKey, i);

		if (k->keycode == keycode) {
			if (def_index_out != NULL)
				*def_index_out = k->def_index;
			return TRUE;
		}
	}

	return FALSE;
}

static void
applet_media_key_dispatch (guint def_index)
{
	MultimediaControlApplet *applet;
	const McMediaKeyDef *def = &applet_media_keys[def_index];

	applet = applet_media_keys_target ();
	if (applet == NULL)
		return;

	mc_player_entry_send_command (applet->selected, def->method);
}

static GdkFilterReturn
applet_media_key_filter (GdkXEvent *gxevent,
                         GdkEvent  *event,
                         gpointer   data)
{
	GdkDisplay *gdk_display;
	Display *xdisplay;
	XEvent *xevent = (XEvent *) gxevent;
	XIDeviceEvent *device_event;
	gboolean fetched = FALSE;
	guint def_index = 0;
	gboolean matched;

	(void) event;
	(void) data;

	if (!applet_xi_active ||
	    !applet_xi_ready ||
	    xevent->type != GenericEvent ||
	    xevent->xgeneric.extension != applet_xi_opcode ||
	    xevent->xcookie.evtype != XI_KeyPress)
		return GDK_FILTER_CONTINUE;

	gdk_display = gdk_display_get_default ();
	if (gdk_display == NULL || !GDK_IS_X11_DISPLAY (gdk_display))
		return GDK_FILTER_CONTINUE;

	xdisplay = gdk_x11_display_get_xdisplay (gdk_display);

	/*
	 * GDK3 already calls XGetEventData() before dispatching filters
	 * and XFreeEventData() afterward. Only fetch/free if data is NULL
	 * so we never free GDK's cookie out from under it.
	 */
	if (xevent->xcookie.data == NULL)
		fetched = XGetEventData (xdisplay, &xevent->xcookie);

	device_event = (XIDeviceEvent *) xevent->xcookie.data;
	matched = (device_event != NULL) &&
	          applet_media_key_find ((KeyCode) device_event->detail, &def_index);

	if (matched) {
		const McMediaKeyDef *def = &applet_media_keys[def_index];

		if (!(def->ignore_repeat && (device_event->flags & XIKeyRepeat)))
			applet_media_key_dispatch (def_index);
	}

	if (fetched)
		XFreeEventData (xdisplay, &xevent->xcookie);

	/*
	 * Only swallow events for our grabbed media keycodes; let all
	 * other XI_KeyPress events reach GTK dialogs and menus normally.
	 */
	return matched ? GDK_FILTER_REMOVE : GDK_FILTER_CONTINUE;
}

static void
applet_keymap_changed (GdkKeymap *keymap, gpointer user_data)
{
	GdkDisplay *gdk_display;

	(void) keymap;
	(void) user_data;

	if (!applet_xi_active)
		return;

	gdk_display = gdk_display_get_default ();
	if (gdk_display == NULL || !GDK_IS_X11_DISPLAY (gdk_display))
		return;

	applet_media_keys_release_grabs (gdk_display);
	applet_media_keys_take_grabs (gdk_display);
}

static void
applet_media_keys_release_grabs (GdkDisplay *gdk_display)
{
	Display *xdisplay;
	Window root;
	XIGrabModifiers modifiers[8];
	guint i, j;

	if (!applet_xi_ready || applet_xi_grabbed == NULL)
		return;

	xdisplay = gdk_x11_display_get_xdisplay (gdk_display);
	root = gdk_x11_window_get_xid (gdk_get_default_root_window ());

	for (j = 0; j < applet_xi_n_masks; j++) {
		modifiers[j].modifiers = applet_xi_masks[j];
		modifiers[j].status = 0;
	}

	gdk_x11_display_error_trap_push (gdk_display);

	for (i = 0; i < applet_xi_grabbed->len; i++) {
		McGrabbedKey *k = &g_array_index (applet_xi_grabbed, McGrabbedKey, i);

		if (applet_xi_n_masks > 0)
			XIUngrabKeycode (xdisplay, XIAllMasterDevices, k->keycode,
			                 root, (int) applet_xi_n_masks, modifiers);
	}

	gdk_x11_display_error_trap_pop_ignored (gdk_display);

	g_array_set_size (applet_xi_grabbed, 0);
}

static void
applet_media_keys_take_grabs (GdkDisplay *gdk_display)
{
	Display *xdisplay;
	Window root;
	GdkKeymap *keymap;
	unsigned char bits[XIMaskLen (XI_KeyPress)];
	XIEventMask mask;
	XIGrabModifiers modifiers[8];
	guint i, j;

	xdisplay = gdk_x11_display_get_xdisplay (gdk_display);

	if (!applet_xi_checked) {
		int event, error;
		int major = 2, minor = 2;

		applet_xi_checked = TRUE;
		if (XQueryExtension (xdisplay, "XInputExtension",
		                     &applet_xi_opcode, &event, &error) &&
		    XIQueryVersion (xdisplay, &major, &minor) == Success)
			applet_xi_ready = TRUE;
	}

	if (!applet_xi_ready)
		return;

	if (applet_xi_grabbed == NULL)
		applet_xi_grabbed = g_array_new (FALSE, FALSE, sizeof (McGrabbedKey));
	else
		g_array_set_size (applet_xi_grabbed, 0);

	applet_compute_ignored_masks (xdisplay);

	memset (bits, 0, sizeof (bits));
	XISetMask (bits, XI_KeyPress);
	mask.deviceid = XIAllMasterDevices;
	mask.mask_len = sizeof (bits);
	mask.mask = bits;

	root = gdk_x11_window_get_xid (gdk_get_default_root_window ());
	keymap = gdk_keymap_get_for_display (gdk_display);

	gdk_x11_display_error_trap_push (gdk_display);

	for (i = 0; i < G_N_ELEMENTS (applet_media_keys); i++) {
		GdkKeymapKey *keys = NULL;
		gint n_keys = 0;
		gint k;

		if (!gdk_keymap_get_entries_for_keyval (keymap,
		                                        (guint) applet_media_keys[i].keysym,
		                                        &keys, &n_keys))
			continue;

		for (k = 0; k < n_keys; k++) {
			KeyCode keycode;
			McGrabbedKey entry;

			/*
			 * Only grab level-0 keycodes so shifted aliases
			 * (e.g. Shift+AudioPlay -> AudioPause on evdev)
			 * do not collide with the primary keycode, while
			 * capturing all distinct physical keycodes such
			 * as Bluetooth AVRCP KEY_PLAYCD / KEY_PLAY.
			 */
			if (keys[k].level != 0)
				continue;

			keycode = (KeyCode) keys[k].keycode;
			if (keycode == 0 || applet_media_key_find (keycode, NULL))
				continue;

			for (j = 0; j < applet_xi_n_masks; j++) {
				modifiers[j].modifiers = applet_xi_masks[j];
				modifiers[j].status = 0;
			}

			XIGrabKeycode (xdisplay, XIAllMasterDevices, keycode, root,
			               XIGrabModeAsync, XIGrabModeAsync, FALSE,
			               &mask, (int) applet_xi_n_masks, modifiers);

			entry.keycode = keycode;
			entry.def_index = i;
			g_array_append_val (applet_xi_grabbed, entry);
		}

		g_free (keys);
	}

	gdk_x11_display_error_trap_pop_ignored (gdk_display);
}
#endif /* GDK_WINDOWING_X11 */

void
applet_media_keys_register (MultimediaControlApplet *applet)
{
	applet_media_key_instances = g_slist_prepend (applet_media_key_instances,
	                                              applet);
	applet_media_keys_sync ();
}

void
applet_media_keys_unregister (MultimediaControlApplet *applet)
{
	applet_media_key_instances = g_slist_remove (applet_media_key_instances,
	                                             applet);
	applet_media_keys_sync ();
}

void
applet_media_keys_prioritize (MultimediaControlApplet *applet)
{
	if (g_slist_find (applet_media_key_instances, applet) != NULL) {
		applet_media_key_instances = g_slist_remove (applet_media_key_instances,
		                                             applet);
		applet_media_key_instances = g_slist_prepend (applet_media_key_instances,
		                                              applet);
	}
}

void
applet_media_keys_sync (void)
{
#ifdef GDK_WINDOWING_X11
	GdkDisplay *gdk_display;
	GdkKeymap *keymap;
	gboolean want_grabs = FALSE;
	GSList *l;

	gdk_display = gdk_display_get_default ();
	if (gdk_display == NULL || !GDK_IS_X11_DISPLAY (gdk_display))
		return;

	for (l = applet_media_key_instances; l != NULL; l = l->next) {
		MultimediaControlApplet *inst = l->data;

		if (inst->grab_media_keys && inst->players != NULL) {
			want_grabs = TRUE;
			break;
		}
	}

	if (want_grabs && !applet_xi_active) {
		applet_media_keys_take_grabs (gdk_display);
		if (applet_xi_ready) {
			gdk_window_add_filter (NULL, applet_media_key_filter, NULL);
			keymap = gdk_keymap_get_for_display (gdk_display);
			applet_keymap_handler_id = g_signal_connect (
					keymap, "keys-changed",
					G_CALLBACK (applet_keymap_changed), NULL);
			applet_xi_active = TRUE;
		}
	}
	else if (!want_grabs && applet_xi_active) {
		applet_media_keys_release_grabs (gdk_display);
		gdk_window_remove_filter (NULL, applet_media_key_filter, NULL);
		if (applet_keymap_handler_id != 0) {
			keymap = gdk_keymap_get_for_display (gdk_display);
			g_signal_handler_disconnect (keymap, applet_keymap_handler_id);
			applet_keymap_handler_id = 0;
		}
		g_clear_pointer (&applet_xi_grabbed, g_array_unref);
		applet_xi_active = FALSE;
	}
#endif /* GDK_WINDOWING_X11 */
}
