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

#ifndef __MULTIMEDIA_CONTROL_MEDIA_KEYS_H__
#define __MULTIMEDIA_CONTROL_MEDIA_KEYS_H__

#include "applet.h"

void applet_media_keys_register   (MultimediaControlApplet *applet);
void applet_media_keys_unregister (MultimediaControlApplet *applet);
void applet_media_keys_prioritize (MultimediaControlApplet *applet);
void applet_media_keys_sync       (void);

#endif /* __MULTIMEDIA_CONTROL_MEDIA_KEYS_H__ */
