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

#include "menu.h"

#include <glib/gi18n.h>

#include "../config.h"
#include "player-entry.h"
#include "settings.h"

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

static void
preferences_activated (GtkAction               *action,
                       MultimediaControlApplet *applet)
{
	(void) action;
	multimedia_control_preferences_show (applet);
}

static const GtkActionEntry applet_menu_actions[] = {
	{ "Preferences", GTK_STOCK_PREFERENCES, N_("_Preferences"), NULL, NULL,
	  G_CALLBACK (preferences_activated) },
	{ "About", GTK_STOCK_ABOUT, N_("_About"), NULL, NULL,
	  G_CALLBACK (multimedia_control_about_show) },
};

static gchar *
applet_now_playing_text (MultimediaControlApplet *applet)
{
	McPlayerEntry *entry = applet->selected;
	gchar *text, *truncated;

	if (entry == NULL)
		return g_strdup (_("no player detected"));

	text = mc_player_entry_track_text (entry);
	truncated = mc_truncate_text (text, 48);
	g_free (text);

	return truncated;
}

void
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
		mc_player_entry_request_art (entry);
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

		track = mc_player_entry_track_text (entry);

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
			mc_player_entry_request_art (entry);
		}
	}
	else {
		gtk_image_clear (GTK_IMAGE (entry->menu_image));
		gtk_widget_hide (entry->menu_image);
	}
}

void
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

void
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
 * Show the image of a menu entry: the ui manager only displays
 * menu images when they are explicitly enabled.
 */
static void
applet_menu_item_keep_image (GtkAction *action)
{
	GSList *proxies;

	if (action == NULL)
		return;

	proxies = gtk_action_get_proxies (action);
	if (proxies == NULL || !GTK_IS_IMAGE_MENU_ITEM (proxies->data))
		return;

	gtk_image_menu_item_set_always_show_image (GTK_IMAGE_MENU_ITEM (proxies->data),
	                                           TRUE);
}

void
applet_menu_setup (MultimediaControlApplet *applet)
{
	GtkWidget *item;
	GSList *proxies;

	applet->action_group = gtk_action_group_new ("MultimediaControlAppletActions");
	gtk_action_group_set_translation_domain (applet->action_group,
	                                         GETTEXT_PACKAGE);
	gtk_action_group_add_actions (applet->action_group, applet_menu_actions,
	                              G_N_ELEMENTS (applet_menu_actions), applet);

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

void
applet_menu_teardown (MultimediaControlApplet *applet)
{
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

	g_clear_object (&applet->action_group);
	applet->now_playing_action = NULL;
	applet->players_action = NULL;
}
