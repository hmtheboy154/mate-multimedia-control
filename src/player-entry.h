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

#ifndef __MULTIMEDIA_CONTROL_PLAYER_ENTRY_H__
#define __MULTIMEDIA_CONTROL_PLAYER_ENTRY_H__

#include "applet.h"

#define MC_TYPE_PLAYER_ENTRY (mc_player_entry_get_type ())
G_DECLARE_FINAL_TYPE (McPlayerEntry, mc_player_entry, MC, PLAYER_ENTRY, GObject)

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

McPlayerEntry *mc_player_entry_new                 (MultimediaControlApplet *applet,
                                                    PlayerctlPlayer         *player,
                                                    PlayerctlPlayerName     *player_name);
void           mc_player_entry_detach              (McPlayerEntry           *entry);
void           mc_player_entry_clear_menu_refs     (McPlayerEntry           *entry);
void           mc_player_entry_refresh_metadata    (McPlayerEntry           *entry);
void           mc_player_entry_update_from_variant (McPlayerEntry           *entry,
                                                    GVariant                *metadata);
void           mc_player_entry_request_art         (McPlayerEntry           *entry);
gchar         *mc_player_entry_track_text          (McPlayerEntry           *entry);
void           mc_player_entry_send_command        (McPlayerEntry           *entry,
                                                    const gchar             *method);
gchar         *mc_truncate_text                    (const gchar             *text,
                                                    glong                    max_chars);

#endif /* __MULTIMEDIA_CONTROL_PLAYER_ENTRY_H__ */
