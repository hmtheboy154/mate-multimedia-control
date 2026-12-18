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
#include <string.h>

#include "../config.h"
#include "applet.h"
#include "media-keys.h"
#include "menu.h"
#include "player-entry.h"
#include "settings.h"

/*
 * Multimedia control applet.
 *
 * All MPRIS2 players are discovered through a PlayerctlPlayerManager.
 * Each one is remembered in an McPlayerEntry with its cached metadata
 * so the popup menu can show what is playing and allow switching the
 * controlled player.
 */

/*
 * Display name for a player in menus and tooltips. Keeps the plain
 * player name unless multiple tracked instances share the same name
 * (e.g. multiple chromium/kdeconnect instances), in which case the
 * instance suffix is appended to disambiguate them.
 */
gchar *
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
void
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
		track = mc_player_entry_track_text (entry);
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
 * Player selection.
 */
void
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
	(void) player;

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
	(void) player;

	if (entry->applet == NULL)
		return;

	if (metadata != NULL && g_variant_is_of_type (metadata, G_VARIANT_TYPE_VARDICT))
		mc_player_entry_update_from_variant (entry, metadata);
	else
		mc_player_entry_refresh_metadata (entry);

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

	entry = mc_player_entry_new (applet, player, player_name);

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

	mc_player_entry_refresh_metadata (entry);

	applet->players = g_list_append (applet->players, entry);

	/*
	 * Select the first player detected.
	 */
	if (applet->selected == NULL) {
		applet->selected = entry;
		applet_menu_refresh (applet);
	}

	applet_update_buttons (applet);
	applet_menu_players_rebuild (applet);
	applet_media_keys_sync ();
}

static void
manager_name_appeared (PlayerctlPlayerManager  *manager,
                       PlayerctlPlayerName     *player_name,
                       MultimediaControlApplet *applet)
{
	(void) manager;
	applet_add_player (applet, player_name);
}

static void
manager_player_vanished (PlayerctlPlayerManager  *manager,
                         PlayerctlPlayer         *player,
                         MultimediaControlApplet *applet)
{
	McPlayerEntry *entry;

	(void) manager;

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
 * Player buttons.
 */
static void
player_button_prev (GtkWidget               *widget,
                    MultimediaControlApplet *applet)
{
	(void) widget;
	mc_player_entry_send_command (applet->selected, "Previous");
}

static void
player_button_play_pause (GtkWidget               *widget,
                          MultimediaControlApplet *applet)
{
	(void) widget;
	mc_player_entry_send_command (applet->selected, "PlayPause");
}

static void
player_button_stop (GtkWidget               *widget,
                    MultimediaControlApplet *applet)
{
	(void) widget;
	mc_player_entry_send_command (applet->selected, "Stop");
}

static void
player_button_next (GtkWidget               *widget,
                    MultimediaControlApplet *applet)
{
	(void) widget;
	mc_player_entry_send_command (applet->selected, "Next");
}

/*
 * GSettings.
 */
static void
applet_settings_changed (GSettings               *settings,
                         const gchar             *key,
                         MultimediaControlApplet *applet)
{
	(void) key;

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
	(void) response_id;
	gtk_widget_destroy (GTK_WIDGET (dialog));
	applet->about_dialog = NULL;
}

void
multimedia_control_about_show (GtkAction               *action,
                               MultimediaControlApplet *applet)
{
	const gchar *authors[] = {
		"Matias De Lellis <mati86dl@gmail.com>",
		"hmtheboy154 <buingoc67@gmail.com>",
		NULL
	};

	(void) action;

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
 * Applet construction and destruction.
 */
static void
applet_destroy (MatePanelApplet         *applet_widget,
                MultimediaControlApplet *applet)
{
	GList *l;

	(void) applet_widget;
	g_assert (applet != NULL);

	/*
	 * Give the multimedia keys of the session back if this was the
	 * last instance requiring them.
	 */
	applet_media_keys_unregister (applet);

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
	applet_menu_teardown (applet);

	/*
	 * Detach every entry before freeing the applet so in-flight
	 * GTasks (which hold a ref on McPlayerEntry) cannot dereference
	 * the freed applet struct on completion.
	 */
	for (l = applet->players; l != NULL; l = l->next)
		mc_player_entry_detach (MC_PLAYER_ENTRY (l->data));
	g_list_free_full (applet->players, g_object_unref);
	applet->players = NULL;
	applet->selected = NULL;

	if (applet->settings != NULL) {
		g_signal_handlers_disconnect_by_data (G_OBJECT (applet->settings),
		                                      applet);
		g_clear_object (&applet->settings);
	}

	if (applet->manager != NULL) {
		g_signal_handlers_disconnect_by_func (G_OBJECT (applet->manager),
		                                      G_CALLBACK (manager_name_appeared),
		                                      applet);
		g_signal_handlers_disconnect_by_func (G_OBJECT (applet->manager),
		                                      G_CALLBACK (manager_player_vanished),
		                                      applet);
		g_clear_object (&applet->manager);
	}

	g_free (applet);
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

	(void) data;

	if (strcmp (iid, APPLET_ID) != 0)
		return FALSE;

	applet = g_new0 (MultimediaControlApplet, 1);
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
	applet_menu_setup (applet);

	/*
	 * Register this instance for multimedia key routing; grabs are
	 * acquired dynamically once at least one player is active.
	 */
	applet_media_keys_register (applet);

	g_signal_connect (G_OBJECT (applet_widget), "destroy",
	                  G_CALLBACK (applet_destroy), applet);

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
