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

#ifndef __MULTIMEDIA_CONTROL_APPLET_H__
#define __MULTIMEDIA_CONTROL_APPLET_H__

#include <gio/gio.h>
#include <gtk/gtk.h>
#include <mate-panel-applet.h>
#include <playerctl/playerctl.h>

#define APPLET_FACTORY "MultimediaControlAppletFactory"
#define APPLET_ID "MultimediaControlApplet"
#define APPLET_NAME "multimedia-control"

/*
 * Size of the album art icons in the popup menu.
 */
#define MC_ART_SIZE 24

/*
 * GSettings schema and keys.
 */
#define MC_SETTINGS_SCHEMA "org.mate.panel.applets.multimedia-control"
#define MC_SETTINGS_KEY_OTHER_PLAYERS "show-other-players"
#define MC_SETTINGS_KEY_ART_NOW_PLAYING "album-art-now-playing"
#define MC_SETTINGS_KEY_ART_OTHER_PLAYERS "album-art-other-players"
#define MC_SETTINGS_KEY_GRAB_MEDIA_KEYS "grab-media-keys"

typedef struct _McPlayerEntry McPlayerEntry;

typedef struct {
	MatePanelApplet         *applet;

	PlayerctlPlayerManager  *manager;
	GList                   *players;   /* list of McPlayerEntry */
	McPlayerEntry           *selected;  /* NULL when nothing is playing */

	GSettings               *settings;
	gboolean                 show_other_players;
	gboolean                 art_now_playing;
	gboolean                 art_other_players;
	gboolean                 grab_media_keys;

	GtkWidget               *box;
	GtkWidget               *prev_button;
	GtkWidget               *prev_image;
	GtkWidget               *play_button;
	GtkWidget               *play_image;
	GtkWidget               *stop_button;
	GtkWidget               *stop_image;
	GtkWidget               *next_button;
	GtkWidget               *next_image;
	const gchar             *play_icon_name;
	gint                     icon_pixel_size;

	/*
	 * Popup menu. The menu itself is owned by the lib's ui manager;
	 * action_group owns now_playing_action and players_action, and
	 * now_playing_item / players_menu are tracked with weak pointers.
	 */
	GtkActionGroup          *action_group;
	GtkAction               *now_playing_action;
	GtkAction               *players_action;
	GtkWidget               *now_playing_item;   /* weak, may be NULL */
	GtkWidget               *players_menu;       /* weak, may be NULL */

	/*
	 * Settings and about dialogs, kept around to present instead of
	 * duplicating.
	 */
	GtkWidget               *preferences_dialog;
	GtkWidget               *about_dialog;
} MultimediaControlApplet;

void   applet_update_buttons         (MultimediaControlApplet *applet);
void   applet_select_player          (MultimediaControlApplet *applet,
                                      McPlayerEntry           *entry);
gchar *applet_entry_display_name     (MultimediaControlApplet *applet,
                                      McPlayerEntry           *entry);
void   multimedia_control_about_show (GtkAction               *action,
                                      MultimediaControlApplet *applet);

#endif /* __MULTIMEDIA_CONTROL_APPLET_H__ */
