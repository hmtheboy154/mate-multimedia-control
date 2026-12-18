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

#include "player-entry.h"

#include <glib/gstdio.h>
#include <string.h>

#include "art.h"
#include "menu.h"

G_DEFINE_TYPE (McPlayerEntry, mc_player_entry, G_TYPE_OBJECT)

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

gchar *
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
gchar *
mc_player_entry_track_text (McPlayerEntry *entry)
{
	if (entry->artist != NULL && entry->title != NULL)
		return g_strdup_printf ("%s — %s", entry->artist, entry->title);

	if (entry->title != NULL)
		return g_strdup (entry->title);

	if (entry->artist != NULL)
		return g_strdup (entry->artist);

	return g_strdup (entry->name);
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

void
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

void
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
void
mc_player_entry_send_command (McPlayerEntry *entry, const gchar *method)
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

void
mc_player_entry_request_art (McPlayerEntry *entry)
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

void
mc_player_entry_update_from_variant (McPlayerEntry *entry,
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
void
mc_player_entry_refresh_metadata (McPlayerEntry *entry)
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
	g_clear_object (&entry->art);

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

McPlayerEntry *
mc_player_entry_new (MultimediaControlApplet *applet,
                     PlayerctlPlayer         *player,
                     PlayerctlPlayerName     *player_name)
{
	McPlayerEntry *entry;

	entry = g_object_new (MC_TYPE_PLAYER_ENTRY, NULL);
	entry->player = player;
	entry->applet = applet;
	entry->name = g_strdup (player_name->name != NULL ?
	                        player_name->name : player_name->instance);
	entry->instance = g_strdup (player_name->instance);
	entry->source = player_name->source;

	g_object_get (player, "playback-status", &entry->status, NULL);

	return entry;
}
