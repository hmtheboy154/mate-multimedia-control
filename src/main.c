/*************************************************************************/
/* Copyright (C) 2014 matias <mati86dl@gmail.com>                        */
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

#include <glib/gi18n.h>
#include <glib/gstdio.h>
#include <string.h>

#include "../config.h"
#include "applet.h"
#include "art.h"
#include "settings.h"

#ifdef GDK_WINDOWING_X11
#include <gdk/gdkx.h>
#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <X11/XF86keysym.h>
#include <X11/extensions/XInput2.h>
#endif

/*
 * Multimedia control applet.
 *
 * All MPRIS2 players are discovered through a PlayerctlPlayerManager.
 * Each one is remembered with its current metadata so the popup menu
 * can show what is playing and allow switching the player to control.
 */

/*
 * Popup menu definition. The panel appends the standard items
 * (Remove From Panel, Move, Lock) below our entries.
 */
static const char applet_menu_xml[] =
	"<menuitem name='NowPlayingItem' action='NowPlaying'/>"
	"<separator/>"
	"<menu name='PlayersItem' action='Players'/>"
	"<separator/>"
	"<menuitem name='PreferencesItem' action='Preferences'/>"
	"<menuitem name='AboutItem' action='About'/>";

static void applet_update_buttons        (MultimediaControlApplet *applet);
static void applet_menu_refresh          (MultimediaControlApplet *applet);
static void applet_menu_players_refresh  (MultimediaControlApplet *applet);
static void applet_menu_players_rebuild  (MultimediaControlApplet *applet);
static void applet_select_player         (MultimediaControlApplet *applet,
                                          McPlayerEntry           *entry);
static void multimedia_control_about_show (GtkAction               *action,
                                           MultimediaControlApplet *applet);
static void applet_media_keys_sync       (void);
static void applet_media_keys_prioritize (MultimediaControlApplet *applet);
static void player_entry_send_command    (McPlayerEntry           *entry,
                                          const gchar             *method);

static void
preferences_activated (GtkAction               *action,
                       MultimediaControlApplet *applet)
{
	multimedia_control_preferences_show (applet);
}

static const GtkActionEntry applet_menu_actions[] = {
	{ "Preferences", GTK_STOCK_PREFERENCES, N_("_Preferences"), NULL, NULL,
	  G_CALLBACK (preferences_activated) },
	{ "About", GTK_STOCK_ABOUT, N_("_About"), NULL, NULL,
	  G_CALLBACK (multimedia_control_about_show) },
};

/*
 * Player entry.
 */
struct _McPlayerEntry {
	GObject parent_instance;

	PlayerctlPlayer         *player;
	MultimediaControlApplet *applet;
	gchar                   *name;
	gchar                   *instance;
	PlayerctlSource          source;
	PlayerctlPlaybackStatus  status;
	gchar                   *title;
	gchar                   *artist;
	gchar                   *art_url;
	gint64                   art_mtime;
	GdkPixbuf               *art;
	GCancellable            *art_cancel;
	guint                    art_generation;
	gboolean                 art_failed;

	/* Weak pointers to this entry's current Players submenu widgets */
	GtkWidget               *menu_item;
	GtkWidget               *menu_image;
	GtkWidget               *menu_label;
};

G_DEFINE_TYPE (McPlayerEntry, mc_player_entry, G_TYPE_OBJECT);

/*
 * Sanitize a metadata display string: replace control characters and
 * newlines with spaces, strip surrounding whitespace, and normalize
 * empty strings to NULL. Takes ownership of @str.
 */
static gchar *
mc_clean_display_string (gchar *str)
{
	gchar *p;

	if (str == NULL)
		return NULL;

	for (p = str; *p != '\0'; p++) {
		guchar c = (guchar) *p;

		if (c < 0x20 || c == 0x7f)
			*p = ' ';
	}

	g_strstrip (str);
	if (*str == '\0') {
		g_free (str);
		return NULL;
	}

	return str;
}

/*
 * Normalize a URI metadata string: trim whitespace and turn empty
 * strings into NULL. Takes ownership of @uri.
 */
static gchar *
mc_clean_uri_string (gchar *uri)
{
	if (uri == NULL)
		return NULL;

	g_strstrip (uri);
	if (*uri == '\0') {
		g_free (uri);
		return NULL;
	}

	return uri;
}

static gint64
mc_art_url_mtime (const gchar *art_url)
{
	gchar *filename;
	GStatBuf st;
	gint64 mtime = 0;

	if (art_url == NULL || !g_str_has_prefix (art_url, "file://"))
		return 0;

	filename = g_filename_from_uri (art_url, NULL, NULL);
	if (filename != NULL) {
		if (g_stat (filename, &st) == 0)
			mtime = (gint64) st.st_mtime;
		g_free (filename);
	}

	return mtime;
}

static gchar *
mc_truncate_text (const gchar *text, glong max_chars)
{
	gchar *part, *truncated;

	if (text == NULL || max_chars <= 0)
		return g_strdup ("");

	if (g_utf8_strlen (text, -1) <= max_chars)
		return g_strdup (text);

	part = g_utf8_substring (text, 0, max_chars);
	truncated = g_strconcat (part, "…", NULL);
	g_free (part);

	return truncated;
}

/*
 * Text of the current track of an entry: artist and title, falling
 * back to whatever the player reports.
 */
static gchar *
entry_track_text (McPlayerEntry *entry)
{
	if (entry->artist != NULL && entry->title != NULL)
		return g_strdup_printf ("%s — %s", entry->artist, entry->title);

	if (entry->title != NULL)
		return g_strdup (entry->title);

	if (entry->artist != NULL)
		return g_strdup (entry->artist);

	return g_strdup (entry->name);
}

/*
 * Text of the "Now Playing" entry of the selected player.
 */
static gchar *
applet_now_playing_text (MultimediaControlApplet *applet)
{
	McPlayerEntry *entry = applet->selected;
	gchar *text, *truncated;

	if (entry == NULL)
		return g_strdup (_("no player detected"));

	text = entry_track_text (entry);
	truncated = mc_truncate_text (text, 48);
	g_free (text);

	return truncated;
}

static void
mc_player_entry_cancel_art (McPlayerEntry *entry)
{
	entry->art_generation++;

	if (entry->art_cancel != NULL) {
		g_cancellable_cancel (entry->art_cancel);
		g_clear_object (&entry->art_cancel);
	}
}

static void
mc_player_entry_clear_menu_refs (McPlayerEntry *entry)
{
	if (entry->menu_item != NULL) {
		g_object_remove_weak_pointer (G_OBJECT (entry->menu_item),
		                              (gpointer *) &entry->menu_item);
		entry->menu_item = NULL;
	}
	if (entry->menu_image != NULL) {
		g_object_remove_weak_pointer (G_OBJECT (entry->menu_image),
		                              (gpointer *) &entry->menu_image);
		entry->menu_image = NULL;
	}
	if (entry->menu_label != NULL) {
		g_object_remove_weak_pointer (G_OBJECT (entry->menu_label),
		                              (gpointer *) &entry->menu_label);
		entry->menu_label = NULL;
	}
}

static void
mc_player_entry_detach (McPlayerEntry *entry)
{
	mc_player_entry_cancel_art (entry);
	mc_player_entry_clear_menu_refs (entry);

	if (entry->player != NULL) {
		g_signal_handlers_disconnect_by_data (G_OBJECT (entry->player),
		                                      entry);
		g_clear_object (&entry->player);
	}

	entry->applet = NULL;
}

typedef struct {
	gchar *bus_name;
	gchar *method;
} McDbusCmd;

static void
mc_dbus_cmd_free (McDbusCmd *cmd)
{
	g_free (cmd->bus_name);
	g_free (cmd->method);
	g_free (cmd);
}

static void
mpris_call_done (GObject      *source,
                 GAsyncResult *result,
                 gpointer      user_data)
{
	McDbusCmd *cmd = user_data;
	GError *error = NULL;
	GVariant *reply;

	reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source),
	                                       result, &error);
	if (reply != NULL) {
		g_variant_unref (reply);
	}
	else if (error != NULL) {
		g_warning ("Could not send '%s' to '%s': %s",
		           cmd->method, cmd->bus_name, error->message);
		g_clear_error (&error);
	}

	mc_dbus_cmd_free (cmd);
}

static void
mpris_bus_ready (GObject      *source,
                 GAsyncResult *result,
                 gpointer      user_data)
{
	McDbusCmd *cmd = user_data;
	GDBusConnection *conn;
	GError *error = NULL;

	(void) source;

	conn = g_bus_get_finish (result, &error);
	if (conn == NULL) {
		g_warning ("Could not reach D-Bus for '%s': %s",
		           cmd->method, error != NULL ? error->message : "unknown error");
		g_clear_error (&error);
		mc_dbus_cmd_free (cmd);
		return;
	}

	g_dbus_connection_call (conn,
	                        cmd->bus_name,
	                        "/org/mpris/MediaPlayer2",
	                        "org.mpris.MediaPlayer2.Player",
	                        cmd->method,
	                        NULL, NULL,
	                        G_DBUS_CALL_FLAGS_NONE,
	                        5000,
	                        NULL,
	                        mpris_call_done,
	                        cmd);
	g_object_unref (conn);
}

/*
 * Send an MPRIS2 Player method asynchronously so a stalled or slow
 * media player can never freeze the panel applet UI.
 */
static void
player_entry_send_command (McPlayerEntry *entry, const gchar *method)
{
	GBusType bus_type;
	const gchar *target;
	McDbusCmd *cmd;

	if (entry == NULL || method == NULL)
		return;

	target = (entry->instance != NULL && *entry->instance != '\0') ?
	         entry->instance : entry->name;
	if (target == NULL || *target == '\0')
		return;

	bus_type = (entry->source == PLAYERCTL_SOURCE_DBUS_SYSTEM) ?
	           G_BUS_TYPE_SYSTEM : G_BUS_TYPE_SESSION;

	cmd = g_new0 (McDbusCmd, 1);
	cmd->bus_name = g_strdup_printf ("org.mpris.MediaPlayer2.%s", target);
	cmd->method = g_strdup (method);

	g_bus_get (bus_type, NULL, mpris_bus_ready, cmd);
}

static void
art_loaded (GObject      *source_object,
            GAsyncResult *result,
            gpointer      user_data)
{
	McPlayerEntry *entry = MC_PLAYER_ENTRY (source_object);
	guint generation = GPOINTER_TO_UINT (user_data);
	GdkPixbuf *pixbuf;
	GError *error = NULL;

	pixbuf = multimedia_art_get_finish (result, &error);

	/*
	 * Discard results if the entry was detached or its art URL
	 * changed while the load was in flight.
	 */
	if (entry->applet == NULL || generation != entry->art_generation) {
		g_clear_object (&pixbuf);
		g_clear_error (&error);
		return;
	}

	g_clear_object (&entry->art_cancel);

	if (pixbuf == NULL) {
		if (error != NULL) {
			g_debug ("Could not load artwork: %s", error->message);
			g_clear_error (&error);
		}
		entry->art_failed = TRUE;
		return;
	}

	g_clear_object (&entry->art);
	entry->art = pixbuf;

	applet_menu_refresh (entry->applet);
	applet_menu_players_refresh (entry->applet);
}

static void
entry_request_art (McPlayerEntry *entry)
{
	if (entry->applet == NULL ||
	    entry->art_url == NULL ||
	    entry->art != NULL ||
	    entry->art_failed ||
	    entry->art_cancel != NULL)
		return;

	entry->art_cancel = g_cancellable_new ();
	multimedia_art_get_async (entry, entry->art_url, MC_ART_SIZE,
	                          entry->art_cancel, art_loaded,
	                          GUINT_TO_POINTER (entry->art_generation));
}

static void
player_entry_apply_metadata (McPlayerEntry *entry,
                             gchar         *title,
                             gchar         *artist,
                             gchar         *art_url)
{
	gint64 art_mtime;
	gboolean art_changed;

	title = mc_clean_display_string (title);
	artist = mc_clean_display_string (artist);
	art_url = mc_clean_uri_string (art_url);

	art_mtime = mc_art_url_mtime (art_url);
	art_changed = (g_strcmp0 (art_url, entry->art_url) != 0) ||
	              (art_url != NULL &&
	               g_str_has_prefix (art_url, "file://") &&
	               art_mtime != entry->art_mtime);

	if (art_changed) {
		mc_player_entry_cancel_art (entry);
		g_free (entry->art_url);
		entry->art_url = art_url;
		entry->art_mtime = art_mtime;
		entry->art_failed = FALSE;
		g_clear_object (&entry->art);
	}
	else {
		g_free (art_url);
	}

	g_free (entry->title);
	entry->title = title;

	g_free (entry->artist);
	entry->artist = artist;
}

static gchar *
metadata_extract_artist (GVariant *metadata)
{
	GVariant *val;
	gchar *result = NULL;

	val = g_variant_lookup_value (metadata, "xesam:artist", NULL);
	if (val == NULL)
		return NULL;

	if (g_variant_is_of_type (val, G_VARIANT_TYPE_STRING_ARRAY)) {
		gsize len = 0;
		const gchar **artists = g_variant_get_strv (val, &len);
		GString *joined = g_string_new (NULL);
		gsize i;

		for (i = 0; i < len; i++) {
			gchar *item = mc_clean_display_string (g_strdup (artists[i]));

			if (item != NULL) {
				if (joined->len > 0)
					g_string_append (joined, ", ");
				g_string_append (joined, item);
				g_free (item);
			}
		}

		g_free (artists);
		result = g_string_free (joined, joined->len == 0);
	}
	else if (g_variant_is_of_type (val, G_VARIANT_TYPE_STRING)) {
		result = g_strdup (g_variant_get_string (val, NULL));
	}

	g_variant_unref (val);
	return result;
}

static void
player_entry_update_from_variant (McPlayerEntry *entry,
                                  GVariant      *metadata)
{
	const gchar *raw_title = NULL;
	const gchar *raw_art_url = NULL;
	gchar *title = NULL;
	gchar *artist = NULL;
	gchar *art_url = NULL;

	if (g_variant_lookup (metadata, "xesam:title", "&s", &raw_title))
		title = g_strdup (raw_title);

	artist = metadata_extract_artist (metadata);

	if (g_variant_lookup (metadata, "mpris:artUrl", "&s", &raw_art_url))
		art_url = g_strdup (raw_art_url);

	player_entry_apply_metadata (entry, title, artist, art_url);
}

/*
 * Read the metadata of a player into the entry cache.
 */
static void
player_entry_refresh_metadata (McPlayerEntry *entry)
{
	gchar *title, *artist, *art_url;
	GError *error = NULL;

	title = playerctl_player_get_title (entry->player, &error);
	if (error != NULL) {
		g_debug ("Could not read the track title: %s", error->message);
		g_clear_error (&error);
	}

	artist = playerctl_player_get_artist (entry->player, &error);
	if (error != NULL) {
		g_debug ("Could not read the track artist: %s", error->message);
		g_clear_error (&error);
	}

	/*
	 * The metadata of a player that is going away cannot be read
	 * with g_object_get(): playerctl aborts the program on that
	 * error. Use the api that reports errors instead.
	 */
	art_url = playerctl_player_print_metadata_prop (entry->player,
	                                                "mpris:artUrl", &error);
	if (error != NULL) {
		g_debug ("Could not read the album art url: %s", error->message);
		g_clear_error (&error);
	}

	player_entry_apply_metadata (entry, title, artist, art_url);
}

static void
mc_player_entry_dispose (GObject *object)
{
	McPlayerEntry *entry = MC_PLAYER_ENTRY (object);

	mc_player_entry_detach (entry);

	G_OBJECT_CLASS (mc_player_entry_parent_class)->dispose (object);
}

static void
mc_player_entry_finalize (GObject *object)
{
	McPlayerEntry *entry = MC_PLAYER_ENTRY (object);

	g_free (entry->name);
	g_free (entry->instance);
	g_free (entry->title);
	g_free (entry->artist);
	g_free (entry->art_url);

	if (entry->art != NULL)
		g_object_unref (entry->art);

	G_OBJECT_CLASS (mc_player_entry_parent_class)->finalize (object);
}

static void
mc_player_entry_class_init (McPlayerEntryClass *klass)
{
	GObjectClass *object_class = G_OBJECT_CLASS (klass);

	object_class->dispose = mc_player_entry_dispose;
	object_class->finalize = mc_player_entry_finalize;
}

static void
mc_player_entry_init (McPlayerEntry *entry)
{
	(void) entry;
}

/*
 * Display name for a player in menus and tooltips. Keeps the plain
 * player name unless multiple tracked instances share the same name
 * (e.g. multiple chromium/kdeconnect instances), in which case the
 * instance suffix is appended to disambiguate them.
 */
static gchar *
applet_entry_display_name (MultimediaControlApplet *applet,
                           McPlayerEntry           *entry)
{
	GList *l;
	guint same_name = 0;

	if (entry == NULL)
		return g_strdup ("");

	for (l = applet->players; l != NULL; l = l->next) {
		McPlayerEntry *other = l->data;

		if (g_strcmp0 (other->name, entry->name) == 0)
			same_name++;
	}

	if (same_name > 1 &&
	    entry->instance != NULL &&
	    g_strcmp0 (entry->instance, entry->name) != 0) {
		gsize name_len = (entry->name != NULL) ? strlen (entry->name) : 0;

		if (name_len > 0 &&
		    g_str_has_prefix (entry->instance, entry->name) &&
		    entry->instance[name_len] == '.')
			return g_strdup_printf ("%s (%s)", entry->name,
			                        entry->instance + name_len + 1);

		return g_strdup (entry->instance);
	}

	return g_strdup (entry->name != NULL ? entry->name : "");
}

/*
 * Applet widgets.
 */
static void
applet_update_buttons (MultimediaControlApplet *applet)
{
	gboolean prev_sens = FALSE;
	gboolean play_sens = FALSE;
	gboolean stop_sens = FALSE;
	gboolean next_sens = FALSE;
	const gchar *icon_name = "media-playback-start";
	gchar *tooltip = NULL;

	if (applet->selected != NULL) {
		McPlayerEntry *entry = applet->selected;
		gboolean not_stopped = (entry->status != PLAYERCTL_PLAYBACK_STATUS_STOPPED);
		gboolean can_control = FALSE;
		gboolean can_play = FALSE;
		gboolean can_pause = FALSE;
		gboolean can_prev = FALSE;
		gboolean can_next = FALSE;
		gchar *display_name;
		gchar *track;

		if (entry->player != NULL) {
			g_object_get (entry->player,
			              "can-control", &can_control,
			              "can-play", &can_play,
			              "can-pause", &can_pause,
			              "can-go-previous", &can_prev,
			              "can-go-next", &can_next,
			              NULL);
		}

		if (can_control) {
			prev_sens = can_prev;
			play_sens = can_play || can_pause;
			stop_sens = not_stopped;
			next_sens = can_next;
		}
		else {
			prev_sens = not_stopped;
			play_sens = TRUE;
			stop_sens = not_stopped;
			next_sens = not_stopped;
		}

		if (entry->status == PLAYERCTL_PLAYBACK_STATUS_PLAYING)
			icon_name = "media-playback-pause";

		display_name = applet_entry_display_name (applet, entry);
		track = entry_track_text (entry);
		if (g_strcmp0 (track, entry->name) != 0)
			tooltip = g_strdup_printf ("%s — %s", display_name, track);
		else
			tooltip = g_strdup (display_name);
		g_free (track);
		g_free (display_name);
	}

	gtk_widget_set_sensitive (applet->prev_button, prev_sens);
	gtk_widget_set_sensitive (applet->play_button, play_sens);
	gtk_widget_set_sensitive (applet->stop_button, stop_sens);
	gtk_widget_set_sensitive (applet->next_button, next_sens);

	if (applet->play_image != NULL &&
	    g_strcmp0 (applet->play_icon_name, icon_name) != 0) {
		gtk_image_set_from_icon_name (GTK_IMAGE (applet->play_image),
		                              icon_name, GTK_ICON_SIZE_BUTTON);
		if (applet->icon_pixel_size > 0)
			gtk_image_set_pixel_size (GTK_IMAGE (applet->play_image),
			                          applet->icon_pixel_size);
		applet->play_icon_name = icon_name;
	}

	if (applet->selected != NULL) {
		const gchar *play_action =
			(applet->selected->status == PLAYERCTL_PLAYBACK_STATUS_PLAYING) ?
			_("Pause") : _("Play");
		gchar *play_tip = g_strdup_printf ("%s (%s)", play_action, tooltip);

		gtk_widget_set_tooltip_text (applet->play_button, play_tip);
		atk_object_set_name (gtk_widget_get_accessible (applet->play_button),
		                     play_action);
		g_free (play_tip);
	}
	else {
		gtk_widget_set_tooltip_text (applet->play_button, _("No media player detected"));
		atk_object_set_name (gtk_widget_get_accessible (applet->play_button),
		                     _("Play"));
	}

	gtk_widget_set_tooltip_text (GTK_WIDGET (applet->applet),
	                             tooltip != NULL ? tooltip : _("No media player detected"));
	g_free (tooltip);
}

static void
applet_apply_orient (MultimediaControlApplet *applet,
                     MatePanelAppletOrient    orient)
{
	GtkOrientation gtk_orient;

	if (applet->box == NULL)
		return;

	gtk_orient = (orient == MATE_PANEL_APPLET_ORIENT_LEFT ||
	              orient == MATE_PANEL_APPLET_ORIENT_RIGHT) ?
	             GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL;
	gtk_orientable_set_orientation (GTK_ORIENTABLE (applet->box), gtk_orient);
}

static void
applet_change_orient (MatePanelApplet         *applet_widget,
                      MatePanelAppletOrient    orient,
                      MultimediaControlApplet *applet)
{
	(void) applet_widget;
	applet_apply_orient (applet, orient);
}

static void
applet_apply_size (MultimediaControlApplet *applet, guint panel_size)
{
	gint pixel_size;

	if (panel_size < 28)
		pixel_size = 16;
	else if (panel_size < 36)
		pixel_size = 22;
	else if (panel_size < 48)
		pixel_size = 24;
	else
		pixel_size = 32;

	applet->icon_pixel_size = pixel_size;

	if (applet->prev_image != NULL)
		gtk_image_set_pixel_size (GTK_IMAGE (applet->prev_image), pixel_size);
	if (applet->play_image != NULL)
		gtk_image_set_pixel_size (GTK_IMAGE (applet->play_image), pixel_size);
	if (applet->stop_image != NULL)
		gtk_image_set_pixel_size (GTK_IMAGE (applet->stop_image), pixel_size);
	if (applet->next_image != NULL)
		gtk_image_set_pixel_size (GTK_IMAGE (applet->next_image), pixel_size);
}

static void
applet_change_size (MatePanelApplet         *applet_widget,
                    guint                    size,
                    MultimediaControlApplet *applet)
{
	(void) applet_widget;
	applet_apply_size (applet, size);
}

static GtkWidget *
applet_make_button (const gchar  *icon_name,
                    const gchar  *tooltip,
                    GtkWidget   **image_out)
{
	GtkWidget *button, *image;

	button = gtk_button_new ();
	image = gtk_image_new_from_icon_name (icon_name, GTK_ICON_SIZE_BUTTON);
	gtk_button_set_image (GTK_BUTTON (button), image);
	gtk_button_set_always_show_image (GTK_BUTTON (button), TRUE);
	gtk_button_set_relief (GTK_BUTTON (button), GTK_RELIEF_NONE);
	gtk_widget_set_focus_on_click (button, FALSE);
	gtk_widget_set_tooltip_text (button, tooltip);
	atk_object_set_name (gtk_widget_get_accessible (button), tooltip);

	if (image_out != NULL)
		*image_out = image;

	return button;
}

/*
 * Popup menu.
 */
static void
applet_menu_refresh (MultimediaControlApplet *applet)
{
	McPlayerEntry *entry = applet->selected;
	gchar *text, *label;
	GtkWidget *image;

	if (applet->now_playing_action == NULL)
		return;

	text = applet_now_playing_text (applet);
	label = g_strdup_printf (_("Now Playing: %s"), text);
	gtk_action_set_label (applet->now_playing_action, label);
	g_free (label);
	g_free (text);

	/*
	 * Prevent underscores in artist/track names from being parsed
	 * as GTK mnemonics, and update the album art image slot.
	 */
	if (applet->now_playing_item != NULL) {
		gtk_menu_item_set_use_underline (GTK_MENU_ITEM (applet->now_playing_item),
		                                 FALSE);

		if (GTK_IS_IMAGE_MENU_ITEM (applet->now_playing_item)) {
			image = gtk_image_menu_item_get_image (
					GTK_IMAGE_MENU_ITEM (applet->now_playing_item));

			if (image != NULL) {
				if (applet->art_now_playing && entry != NULL && entry->art != NULL)
					gtk_image_set_from_pixbuf (GTK_IMAGE (image), entry->art);
				else
					gtk_image_clear (GTK_IMAGE (image));
			}
		}
	}

	if (applet->art_now_playing && entry != NULL)
		entry_request_art (entry);
}

static void
player_item_toggled (GtkCheckMenuItem *item, McPlayerEntry *entry)
{
	if (entry->applet != NULL && gtk_check_menu_item_get_active (item))
		applet_select_player (entry->applet, entry);
}

static void
applet_menu_player_item_update (MultimediaControlApplet *applet,
                                McPlayerEntry           *entry)
{
	gchar *display_name;

	if (entry->menu_label == NULL || entry->menu_image == NULL)
		return;

	display_name = applet_entry_display_name (applet, entry);

	/*
	 * What is playing on the other players: keep the player name
	 * visible and append its track as "<player> - <Artist — Title>".
	 */
	if (applet->show_other_players && entry != applet->selected) {
		gchar *track, *playing;

		track = entry_track_text (entry);

		if (g_strcmp0 (track, entry->name) != 0)
			playing = g_strdup_printf ("%s - %s", display_name, track);
		else
			playing = g_strdup (display_name);
		g_free (track);

		gtk_label_set_text (GTK_LABEL (entry->menu_label), playing);
		g_free (playing);
	}
	else {
		gtk_label_set_text (GTK_LABEL (entry->menu_label), display_name);
	}

	g_free (display_name);

	/*
	 * Album art in the Players submenu: hide the image widget when
	 * disabled or unavailable so entries do not gain a blank indent.
	 */
	if (applet->art_other_players) {
		if (entry->art != NULL) {
			gtk_image_set_from_pixbuf (GTK_IMAGE (entry->menu_image), entry->art);
			gtk_widget_show (entry->menu_image);
		}
		else {
			gtk_image_clear (GTK_IMAGE (entry->menu_image));
			gtk_widget_hide (entry->menu_image);
			entry_request_art (entry);
		}
	}
	else {
		gtk_image_clear (GTK_IMAGE (entry->menu_image));
		gtk_widget_hide (entry->menu_image);
	}
}

static void
applet_menu_players_refresh (MultimediaControlApplet *applet)
{
	GList *l;

	if (applet->players_menu == NULL)
		return;

	for (l = applet->players; l != NULL; l = l->next)
		applet_menu_player_item_update (applet, MC_PLAYER_ENTRY (l->data));
}

static void
applet_menu_players_clear (MultimediaControlApplet *applet)
{
	GList *l, *children;

	for (l = applet->players; l != NULL; l = l->next)
		mc_player_entry_clear_menu_refs (MC_PLAYER_ENTRY (l->data));

	if (applet->players_menu == NULL)
		return;

	children = gtk_container_get_children (GTK_CONTAINER (applet->players_menu));
	for (l = children; l != NULL; l = l->next)
		gtk_widget_destroy (GTK_WIDGET (l->data));
	g_list_free (children);
}

static void
applet_menu_players_rebuild (MultimediaControlApplet *applet)
{
	GtkWidget *item, *hbox, *image, *label;
	McPlayerEntry *entry;
	GList *l;
	GSList *group = NULL;

	if (applet->players_menu == NULL)
		return;

	applet_menu_players_clear (applet);

	if (applet->players == NULL) {
		item = gtk_menu_item_new_with_label (_("No players detected"));
		gtk_widget_set_sensitive (item, FALSE);
		gtk_menu_shell_append (GTK_MENU_SHELL (applet->players_menu), item);
		gtk_widget_show (item);

		return;
	}

	for (l = applet->players; l != NULL; l = l->next) {
		entry = l->data;

		item = gtk_radio_menu_item_new (group);
		group = gtk_radio_menu_item_get_group (GTK_RADIO_MENU_ITEM (item));

		if (entry == applet->selected)
			gtk_check_menu_item_set_active (GTK_CHECK_MENU_ITEM (item), TRUE);

		hbox = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);

		image = gtk_image_new ();
		gtk_image_set_pixel_size (GTK_IMAGE (image), MC_ART_SIZE);
		gtk_box_pack_start (GTK_BOX (hbox), image, FALSE, FALSE, 0);

		label = gtk_label_new (NULL);
		gtk_label_set_xalign (GTK_LABEL (label), 0.0);
		gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
		gtk_label_set_max_width_chars (GTK_LABEL (label), 48);
		gtk_box_pack_start (GTK_BOX (hbox), label, TRUE, TRUE, 0);

		gtk_container_add (GTK_CONTAINER (item), hbox);
		gtk_widget_show (label);
		gtk_widget_show (hbox);

		entry->menu_item = item;
		entry->menu_image = image;
		entry->menu_label = label;
		g_object_add_weak_pointer (G_OBJECT (item), (gpointer *) &entry->menu_item);
		g_object_add_weak_pointer (G_OBJECT (image), (gpointer *) &entry->menu_image);
		g_object_add_weak_pointer (G_OBJECT (label), (gpointer *) &entry->menu_label);

		applet_menu_player_item_update (applet, entry);

		g_signal_connect_object (G_OBJECT (item), "toggled",
		                         G_CALLBACK (player_item_toggled), entry, 0);

		gtk_menu_shell_append (GTK_MENU_SHELL (applet->players_menu), item);
		gtk_widget_show (item);
	}
}

/*
 * Player selection.
 */
static void
applet_select_player (MultimediaControlApplet *applet, McPlayerEntry *entry)
{
	if (applet->selected == entry)
		return;

	applet->selected = entry;
	applet_media_keys_prioritize (applet);

	applet_update_buttons (applet);
	applet_menu_refresh (applet);
	applet_menu_players_refresh (applet);
}

/*
 * Playerctl signals.
 */
static void
player_capabilities_changed (GObject       *object,
                             GParamSpec    *pspec,
                             McPlayerEntry *entry)
{
	(void) object;
	(void) pspec;

	if (entry->applet == NULL)
		return;

	if (entry == entry->applet->selected)
		applet_update_buttons (entry->applet);
}

static void
player_playback_status (PlayerctlPlayer          *player,
                        PlayerctlPlaybackStatus   playback_status,
                        McPlayerEntry            *entry)
{
	if (entry->applet == NULL)
		return;

	entry->status = playback_status;

	if (entry == entry->applet->selected)
		applet_update_buttons (entry->applet);
}

static void
player_metadata (PlayerctlPlayer *player,
                 GVariant        *metadata,
                 McPlayerEntry   *entry)
{
	if (entry->applet == NULL)
		return;

	if (metadata != NULL && g_variant_is_of_type (metadata, G_VARIANT_TYPE_VARDICT))
		player_entry_update_from_variant (entry, metadata);
	else
		player_entry_refresh_metadata (entry);

	if (entry == entry->applet->selected) {
		applet_update_buttons (entry->applet);
		applet_menu_refresh (entry->applet);
	}

	applet_menu_players_refresh (entry->applet);
}

/*
 * Player management.
 */
static McPlayerEntry *
applet_find_entry (MultimediaControlApplet *applet, PlayerctlPlayer *player)
{
	GList *l;

	for (l = applet->players; l != NULL; l = l->next) {
		McPlayerEntry *entry = l->data;

		if (entry->player == player)
			return entry;
	}

	return NULL;
}

static void
applet_add_player (MultimediaControlApplet *applet,
                   PlayerctlPlayerName     *player_name)
{
	McPlayerEntry *entry;
	PlayerctlPlayer *player;
	GError *error = NULL;
	GList *l;

	/*
	 * Players like audacious flicker their MPRIS name while
	 * starting up; skip the entry when it is already tracked.
	 */
	for (l = applet->players; l != NULL; l = l->next) {
		McPlayerEntry *old = MC_PLAYER_ENTRY (l->data);

		if (g_strcmp0 (old->name, player_name->name) == 0 &&
		    g_strcmp0 (old->instance, player_name->instance) == 0)
			return;
	}

	player = playerctl_player_new_from_name (player_name, &error);
	if (player == NULL) {
		g_warning ("Could not connect to player '%s': %s",
		           player_name->name != NULL ? player_name->name : "?",
		           error != NULL ? error->message : "unknown error");
		g_clear_error (&error);
		return;
	}

	playerctl_player_manager_manage_player (applet->manager, player);

	entry = g_object_new (MC_TYPE_PLAYER_ENTRY, NULL);
	entry->player = player;
	entry->applet = applet;
	entry->name = g_strdup (player_name->name != NULL ? player_name->name : player_name->instance);
	entry->instance = g_strdup (player_name->instance);
	entry->source = player_name->source;

	g_object_get (player, "playback-status", &entry->status, NULL);

	g_signal_connect (G_OBJECT (player), "playback-status",
	                  G_CALLBACK (player_playback_status), entry);
	g_signal_connect (G_OBJECT (player), "metadata",
	                  G_CALLBACK (player_metadata), entry);
	g_signal_connect (G_OBJECT (player), "notify::can-control",
	                  G_CALLBACK (player_capabilities_changed), entry);
	g_signal_connect (G_OBJECT (player), "notify::can-play",
	                  G_CALLBACK (player_capabilities_changed), entry);
	g_signal_connect (G_OBJECT (player), "notify::can-pause",
	                  G_CALLBACK (player_capabilities_changed), entry);
	g_signal_connect (G_OBJECT (player), "notify::can-go-previous",
	                  G_CALLBACK (player_capabilities_changed), entry);
	g_signal_connect (G_OBJECT (player), "notify::can-go-next",
	                  G_CALLBACK (player_capabilities_changed), entry);

	player_entry_refresh_metadata (entry);

	applet->players = g_list_append (applet->players, entry);

	/*
	 * Select the first player detected.
	 */
	if (applet->selected == NULL) {
		applet->selected = entry;
		applet_update_buttons (applet);
		applet_menu_refresh (applet);
	}

	applet_menu_players_rebuild (applet);
	applet_media_keys_sync ();
}

static void
manager_name_appeared (PlayerctlPlayerManager  *manager,
                       PlayerctlPlayerName     *player_name,
                       MultimediaControlApplet *applet)
{
	applet_add_player (applet, player_name);
}

static void
manager_player_vanished (PlayerctlPlayerManager  *manager,
                         PlayerctlPlayer         *player,
                         MultimediaControlApplet *applet)
{
	McPlayerEntry *entry;

	entry = applet_find_entry (applet, player);
	if (entry == NULL)
		return;

	applet->players = g_list_remove (applet->players, entry);

	if (applet->selected == entry) {
		/*
		 * Fall back to the first remaining player.
		 */
		applet->selected = (applet->players != NULL) ? applet->players->data : NULL;
	}

	mc_player_entry_detach (entry);
	g_object_unref (entry);

	applet_update_buttons (applet);
	applet_menu_refresh (applet);
	applet_menu_players_rebuild (applet);
	applet_media_keys_sync ();
}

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

	player_entry_send_command (applet->selected, def->method);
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

static void
applet_media_keys_prioritize (MultimediaControlApplet *applet)
{
	if (g_slist_find (applet_media_key_instances, applet) != NULL) {
		applet_media_key_instances = g_slist_remove (applet_media_key_instances,
		                                             applet);
		applet_media_key_instances = g_slist_prepend (applet_media_key_instances,
		                                              applet);
	}
}

static void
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

/*
 * Player buttons.
 */
static void
player_button_prev (GtkWidget               *widget,
                    MultimediaControlApplet *applet)
{
	player_entry_send_command (applet->selected, "Previous");
}

static void
player_button_play_pause (GtkWidget               *widget,
                          MultimediaControlApplet *applet)
{
	player_entry_send_command (applet->selected, "PlayPause");
}

static void
player_button_stop (GtkWidget               *widget,
                    MultimediaControlApplet *applet)
{
	player_entry_send_command (applet->selected, "Stop");
}

static void
player_button_next (GtkWidget               *widget,
                    MultimediaControlApplet *applet)
{
	player_entry_send_command (applet->selected, "Next");
}

/*
 * GSettings.
 */
static void
applet_settings_changed (GSettings               *settings,
                         const gchar             *key,
                         MultimediaControlApplet *applet)
{
	applet->show_other_players = g_settings_get_boolean (settings, MC_SETTINGS_KEY_OTHER_PLAYERS);
	applet->art_now_playing = g_settings_get_boolean (settings, MC_SETTINGS_KEY_ART_NOW_PLAYING);
	applet->art_other_players = g_settings_get_boolean (settings, MC_SETTINGS_KEY_ART_OTHER_PLAYERS);
	applet->grab_media_keys = g_settings_get_boolean (settings, MC_SETTINGS_KEY_GRAB_MEDIA_KEYS);

	applet_menu_refresh (applet);
	applet_menu_players_refresh (applet);
	applet_media_keys_sync ();
}

static void
applet_settings_sync (MultimediaControlApplet *applet)
{
	applet_settings_changed (applet->settings, "", applet);
}

/*
 * About dialog.
 */
static void
about_response (GtkDialog               *dialog,
                gint                     response_id,
                MultimediaControlApplet *applet)
{
	gtk_widget_destroy (GTK_WIDGET (dialog));
	applet->about_dialog = NULL;
}

static void
multimedia_control_about_show (GtkAction               *action,
                               MultimediaControlApplet *applet)
{
	const gchar *authors[] = {
		"Matias De Lellis <mati86dl@gmail.com>",
		"hmtheboy154 <buingoc67@gmail.com>",
		NULL
	};

	if (applet->about_dialog != NULL) {
		gtk_window_present (GTK_WINDOW (applet->about_dialog));
		return;
	}

	applet->about_dialog = gtk_about_dialog_new ();
	gtk_window_set_icon_name (GTK_WINDOW (applet->about_dialog),
	                          "multimedia-player");
	g_signal_connect (G_OBJECT (applet->about_dialog), "response",
	                  G_CALLBACK (about_response), applet);
	g_object_set (applet->about_dialog,
	              "program-name", _("Multimedia Controls"),
	              "version", PACKAGE_VERSION,
	              "copyright", "Copyright © 2014 Matias De Lellis\nCopyright © 2026 hmtheboy154",
	              "comments", _("Control MPRIS2 compatible media players from the MATE panel"),
	              "website", "https://github.com/hmtheboy154/mate-multimedia-control",
	              "website-label", _("Multimedia Controls website"),
	              "logo-icon-name", "multimedia-player",
	              "license-type", GTK_LICENSE_GPL_3_0,
	              "authors", authors,
	              NULL);
	g_signal_connect (G_OBJECT (applet->about_dialog), "destroy",
	                  G_CALLBACK (gtk_widget_destroyed), &applet->about_dialog);

	gtk_widget_show (applet->about_dialog);
}

/*
 * Show the image of a menu entry: the ui manager only displays
 * menu images when they are explicitly enabled.
 */
static void
applet_menu_item_keep_image (GtkAction *action)
{
	GSList *proxies;

	proxies = gtk_action_get_proxies (action);
	if (proxies == NULL || !GTK_IS_IMAGE_MENU_ITEM (proxies->data))
		return;

	gtk_image_menu_item_set_always_show_image (GTK_IMAGE_MENU_ITEM (proxies->data),
	                                           TRUE);
}

/*
 * Popup menu setup.
 *
 * The menu is owned by the lib's ui manager, and it is built with
 * actions. We only take our proxies to update them dynamically:
 * the "Now Playing" entry shows the current track (with its album
 * art when enabled), and the "Players" entry offers a submenu with
 * a radio item per player.
 */
static void
applet_setup_menu (MultimediaControlApplet *applet)
{
	GtkWidget *item;
	GSList *proxies;

	applet->now_playing_action = gtk_action_new ("NowPlaying",
	                                             _("Now Playing"), NULL, NULL);
	gtk_action_set_sensitive (applet->now_playing_action, FALSE);
	gtk_action_group_add_action (applet->action_group,
	                             applet->now_playing_action);
	g_object_unref (applet->now_playing_action);

	applet->players_action = gtk_action_new ("Players",
	                                         _("Players"), NULL, NULL);
	/*
	 * The ui manager hides submenu entries with an empty submenu;
	 * the player list is filled dynamically, so the entry must
	 * always stay visible.
	 */
	g_object_set (applet->players_action, "hide-if-empty", FALSE, NULL);
	gtk_action_group_add_action (applet->action_group,
	                             applet->players_action);
	g_object_unref (applet->players_action);

	mate_panel_applet_setup_menu (applet->applet, applet_menu_xml,
	                              applet->action_group);

	/*
	 * The "Now Playing" proxy is a GtkImageMenuItem: enable its
	 * image slot for the album art and disable mnemonic parsing.
	 */
	proxies = gtk_action_get_proxies (applet->now_playing_action);
	if (proxies != NULL && GTK_IS_MENU_ITEM (proxies->data)) {
		applet->now_playing_item = GTK_WIDGET (proxies->data);
		g_object_add_weak_pointer (G_OBJECT (applet->now_playing_item),
		                           (gpointer *) &applet->now_playing_item);
		gtk_menu_item_set_use_underline (GTK_MENU_ITEM (applet->now_playing_item),
		                                 FALSE);

		if (GTK_IS_IMAGE_MENU_ITEM (applet->now_playing_item)) {
			GtkWidget *image;

			gtk_image_menu_item_set_always_show_image (
					GTK_IMAGE_MENU_ITEM (applet->now_playing_item), TRUE);
			image = gtk_image_new ();
			gtk_image_set_pixel_size (GTK_IMAGE (image), MC_ART_SIZE);
			gtk_image_menu_item_set_image (
					GTK_IMAGE_MENU_ITEM (applet->now_playing_item), image);
		}
	}

	/*
	 * The "Players" proxy holds the empty submenu created by the
	 * ui manager; we fill it with a radio item per player.
	 */
	proxies = gtk_action_get_proxies (applet->players_action);
	if (proxies != NULL && GTK_IS_MENU_ITEM (proxies->data)) {
		item = GTK_WIDGET (proxies->data);
		applet->players_menu = gtk_menu_item_get_submenu (GTK_MENU_ITEM (item));
		if (applet->players_menu != NULL)
			g_object_add_weak_pointer (G_OBJECT (applet->players_menu),
			                           (gpointer *) &applet->players_menu);
	}

	/*
	 * The "Preferences" and "About" entries show their stock
	 * icon, like the menus of the other MATE applets.
	 */
	applet_menu_item_keep_image (gtk_action_group_get_action (
			applet->action_group, "Preferences"));
	applet_menu_item_keep_image (gtk_action_group_get_action (
			applet->action_group, "About"));
}

/*
 * Applet construction and destruction.
 */
static void
applet_destroy (MatePanelApplet         *applet_widget,
                MultimediaControlApplet *applet)
{
	g_assert (applet != NULL);

	/*
	 * Give the multimedia keys of the session back if this was the
	 * last instance requiring them.
	 */
	applet_media_key_instances = g_slist_remove (applet_media_key_instances,
	                                             applet);
	applet_media_keys_sync ();

	/*
	 * Close the preferences and about dialogs if they are open.
	 */
	if (applet->preferences_dialog != NULL)
		gtk_widget_destroy (applet->preferences_dialog);
	if (applet->about_dialog != NULL)
		gtk_widget_destroy (applet->about_dialog);

	/*
	 * Clear menu items and weak pointers before freeing players so
	 * radio item signals cannot fire on freed McPlayerEntry objects.
	 */
	applet_menu_players_clear (applet);
	if (applet->now_playing_item != NULL) {
		g_object_remove_weak_pointer (G_OBJECT (applet->now_playing_item),
		                              (gpointer *) &applet->now_playing_item);
		applet->now_playing_item = NULL;
	}
	if (applet->players_menu != NULL) {
		g_object_remove_weak_pointer (G_OBJECT (applet->players_menu),
		                              (gpointer *) &applet->players_menu);
		applet->players_menu = NULL;
	}

	/*
	 * Detach every entry before freeing the applet so in-flight
	 * GTasks (which hold a ref on McPlayerEntry) cannot dereference
	 * the freed applet struct on completion.
	 */
	for (GList *l = applet->players; l != NULL; l = l->next)
		mc_player_entry_detach (MC_PLAYER_ENTRY (l->data));
	g_list_free_full (applet->players, g_object_unref);
	applet->players = NULL;
	applet->selected = NULL;

	if (applet->settings != NULL) {
		g_signal_handlers_disconnect_by_data (G_OBJECT (applet->settings),
		                                      applet);
		g_object_unref (applet->settings);
	}

	if (applet->action_group != NULL)
		g_object_unref (applet->action_group);

	if (applet->manager != NULL) {
		g_signal_handlers_disconnect_by_func (G_OBJECT (applet->manager),
		                                      G_CALLBACK (manager_name_appeared),
		                                      applet);
		g_signal_handlers_disconnect_by_func (G_OBJECT (applet->manager),
		                                      G_CALLBACK (manager_player_vanished),
		                                      applet);

		g_object_unref (applet->manager);
	}

	g_free (applet);

	return;
}

static gboolean
multimedia_control_applet_factory (MatePanelApplet *applet_widget,
                                   const gchar     *iid,
                                   gpointer         data)
{
	MultimediaControlApplet *applet;
	GtkWidget *box, *button;
	GList *names, *l;
	GError *error = NULL;

	if (strcmp (iid, APPLET_ID) != 0)
		return FALSE;

	applet = g_malloc0 (sizeof (MultimediaControlApplet));

	applet->applet = applet_widget;

	/*
	 * GSettings.
	 */
	applet->settings = g_settings_new (MC_SETTINGS_SCHEMA);
	g_signal_connect (G_OBJECT (applet->settings), "changed",
	                  G_CALLBACK (applet_settings_changed), applet);
	applet_settings_sync (applet);

	/*
	 * Mpris2: playerctl backend.
	 */
	applet->manager = playerctl_player_manager_new (&error);
	if (applet->manager == NULL) {
		g_warning ("Could not create the player manager: %s",
		           error != NULL ? error->message : "unknown error");
		g_clear_error (&error);
		g_object_unref (applet->settings);
		g_free (applet);
		return FALSE;
	}

	g_signal_connect (G_OBJECT (applet->manager), "name-appeared",
	                  G_CALLBACK (manager_name_appeared), applet);
	g_signal_connect (G_OBJECT (applet->manager), "player-vanished",
	                  G_CALLBACK (manager_player_vanished), applet);

	/*
	 * Widgets.
	 */
	mate_panel_applet_set_flags (applet_widget, MATE_PANEL_APPLET_EXPAND_MINOR);
	mate_panel_applet_set_background_widget (applet_widget,
	                                         GTK_WIDGET (applet_widget));

	box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
	applet->box = box;

	button = applet_make_button ("media-skip-backward", _("Previous track"),
	                             &applet->prev_image);
	g_signal_connect (G_OBJECT (button), "clicked",
	                  G_CALLBACK (player_button_prev), applet);
	gtk_box_pack_start (GTK_BOX (box), button, FALSE, FALSE, 0);
	applet->prev_button = button;

	button = applet_make_button ("media-playback-start", _("Play"),
	                             &applet->play_image);
	applet->play_icon_name = "media-playback-start";
	g_signal_connect (G_OBJECT (button), "clicked",
	                  G_CALLBACK (player_button_play_pause), applet);
	gtk_box_pack_start (GTK_BOX (box), button, FALSE, FALSE, 0);
	applet->play_button = button;

	button = applet_make_button ("media-playback-stop", _("Stop"),
	                             &applet->stop_image);
	g_signal_connect (G_OBJECT (button), "clicked",
	                  G_CALLBACK (player_button_stop), applet);
	gtk_box_pack_start (GTK_BOX (box), button, FALSE, FALSE, 0);
	applet->stop_button = button;

	button = applet_make_button ("media-skip-forward", _("Next track"),
	                             &applet->next_image);
	g_signal_connect (G_OBJECT (button), "clicked",
	                  G_CALLBACK (player_button_next), applet);
	gtk_box_pack_start (GTK_BOX (box), button, FALSE, FALSE, 0);
	applet->next_button = button;

	gtk_container_add (GTK_CONTAINER (applet_widget), box);

	applet_apply_orient (applet, mate_panel_applet_get_orient (applet_widget));
	applet_apply_size (applet, mate_panel_applet_get_size (applet_widget));
	g_signal_connect (G_OBJECT (applet_widget), "change-orient",
	                  G_CALLBACK (applet_change_orient), applet);
	g_signal_connect (G_OBJECT (applet_widget), "change-size",
	                  G_CALLBACK (applet_change_size), applet);

	/*
	 * Popup menu.
	 */
	applet->action_group = gtk_action_group_new ("MultimediaControlAppletActions");
	gtk_action_group_set_translation_domain (applet->action_group,
	                                         GETTEXT_PACKAGE);
	gtk_action_group_add_actions (applet->action_group, applet_menu_actions,
	                              G_N_ELEMENTS (applet_menu_actions), applet);

	applet_setup_menu (applet);

	/*
	 * Register this instance for multimedia key routing; grabs are
	 * acquired dynamically once at least one player is active.
	 */
	applet_media_key_instances = g_slist_prepend (applet_media_key_instances,
	                                              applet);
	applet_media_keys_sync ();

	g_signal_connect (G_OBJECT (applet_widget), "destroy",
	                  G_CALLBACK (applet_destroy), (gpointer) applet);

	gtk_widget_show_all (GTK_WIDGET (applet_widget));

	/*
	 * Check the players that are already running and ensure the menu
	 * and buttons are initialized even when no players are active.
	 */
	g_object_get (applet->manager, "player-names", &names, NULL);

	for (l = names; l != NULL; l = l->next)
		applet_add_player (applet, l->data);

	applet_update_buttons (applet);
	applet_menu_refresh (applet);
	applet_menu_players_rebuild (applet);

	return TRUE;
}

MATE_PANEL_APPLET_OUT_PROCESS_FACTORY (APPLET_FACTORY, PANEL_TYPE_APPLET,
                                       APPLET_NAME,
                                       multimedia_control_applet_factory, NULL)
