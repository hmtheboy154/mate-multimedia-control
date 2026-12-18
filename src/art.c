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

#include "art.h"

#include <string.h>

#include <gio/gio.h>
#include <glib/gstdio.h>
#include <libsoup/soup.h>

/*
 * Album art handling.
 *
 * Sources are the "mpris:artUrl" metadata entries published by MPRIS2
 * players:
 *  - "file://" and "data:" URIs are decoded directly in a worker thread.
 *  - "http://" and "https://" URIs check the thumbnail cache first (in a
 *    worker thread), download via a main-thread-only SoupSession with a
 *    timeout and size limit on cache miss, validate/scale the image in a
 *    worker thread, and only then save the scaled PNG to the cache.
 */

#define MC_ART_HTTP_TIMEOUT_SECONDS 15
#define MC_ART_IDLE_TIMEOUT_SECONDS 30
#define MC_ART_MAX_BYTES            (8 * 1024 * 1024)
#define MC_ART_READ_CHUNK_SIZE      (64 * 1024)
#define MC_ART_CACHE_MAX_FILES      256

/*
 * Owned and accessed strictly on the default main thread (libsoup3
 * SoupSession is not thread-safe).
 */
static SoupSession *art_session = NULL;

static SoupSession *
art_get_session (void)
{
	if (art_session == NULL) {
		art_session = soup_session_new ();
		soup_session_set_timeout (art_session, MC_ART_HTTP_TIMEOUT_SECONDS);
		soup_session_set_idle_timeout (art_session, MC_ART_IDLE_TIMEOUT_SECONDS);
	}

	return art_session;
}

static gchar *
art_cache_dir (void)
{
	return g_build_filename (g_get_user_cache_dir (),
	                         "mate-multimedia-control", NULL);
}

static gchar *
art_cache_path (const gchar *art_url, gint size)
{
	gchar *hash, *filename, *dir, *path;

	hash = g_compute_checksum_for_string (G_CHECKSUM_SHA256, art_url, -1);
	filename = g_strdup_printf ("%s-%d.png", hash, size);
	dir = art_cache_dir ();
	path = g_build_filename (dir, filename, NULL);

	g_free (hash);
	g_free (filename);
	g_free (dir);

	return path;
}

typedef struct {
	gchar  *path;
	gint64  mtime;
} ArtCacheEntry;

static void
art_cache_entry_free (gpointer data)
{
	ArtCacheEntry *entry = data;

	g_free (entry->path);
	g_free (entry);
}

static gint
art_cache_entry_compare (gconstpointer a, gconstpointer b)
{
	const ArtCacheEntry *ea = *(const ArtCacheEntry * const *) a;
	const ArtCacheEntry *eb = *(const ArtCacheEntry * const *) b;

	if (ea->mtime < eb->mtime)
		return -1;
	if (ea->mtime > eb->mtime)
		return 1;
	return 0;
}

/*
 * Keep the thumbnail cache bounded by evicting the oldest entries when
 * the directory grows beyond MC_ART_CACHE_MAX_FILES.
 */
static void
art_cache_prune (const gchar *dir_path)
{
	GDir *dir;
	const gchar *name;
	GPtrArray *entries;
	guint i, excess;

	dir = g_dir_open (dir_path, 0, NULL);
	if (dir == NULL)
		return;

	entries = g_ptr_array_new_with_free_func (art_cache_entry_free);

	while ((name = g_dir_read_name (dir)) != NULL) {
		gchar *full = g_build_filename (dir_path, name, NULL);
		GStatBuf st;

		if (g_stat (full, &st) == 0 && S_ISREG (st.st_mode)) {
			ArtCacheEntry *entry = g_new0 (ArtCacheEntry, 1);

			entry->path = full;
			entry->mtime = (gint64) st.st_mtime;
			g_ptr_array_add (entries, entry);
		}
		else {
			g_free (full);
		}
	}

	g_dir_close (dir);

	if (entries->len > MC_ART_CACHE_MAX_FILES) {
		g_ptr_array_sort (entries, art_cache_entry_compare);
		excess = entries->len - MC_ART_CACHE_MAX_FILES;

		for (i = 0; i < excess; i++) {
			ArtCacheEntry *entry = g_ptr_array_index (entries, i);

			g_unlink (entry->path);
		}
	}

	g_ptr_array_unref (entries);
}

static void
art_cache_save (const gchar *art_url, gint size, GdkPixbuf *pixbuf)
{
	gchar *dir, *path;
	gchar *png_buf = NULL;
	gsize png_len = 0;

	if (!gdk_pixbuf_save_to_buffer (pixbuf, &png_buf, &png_len, "png", NULL, NULL))
		return;

	dir = art_cache_dir ();
	if (g_mkdir_with_parents (dir, 0700) == 0) {
		path = art_cache_path (art_url, size);
		g_file_set_contents (path, png_buf, (gssize) png_len, NULL);
		g_free (path);
		art_cache_prune (dir);
	}

	g_free (dir);
	g_free (png_buf);
}

static GdkPixbuf *
art_scale_bytes (GBytes        *bytes,
                 gint           size,
                 GCancellable  *cancellable,
                 GError       **error)
{
	GInputStream *stream;
	GdkPixbuf *pixbuf;

	stream = g_memory_input_stream_new_from_bytes (bytes);
	pixbuf = gdk_pixbuf_new_from_stream_at_scale (stream, size, size, TRUE,
	                                              cancellable, error);
	g_object_unref (stream);

	return pixbuf;
}

static GdkPixbuf *
art_load_file (const gchar   *art_url,
               gint           size,
               GCancellable  *cancellable,
               GError       **error)
{
	gchar *filename;
	GFile *file;
	GFileInputStream *stream;
	GdkPixbuf *pixbuf = NULL;

	filename = g_filename_from_uri (art_url, NULL, error);
	if (filename == NULL)
		return NULL;

	file = g_file_new_for_path (filename);
	g_free (filename);

	stream = g_file_read (file, cancellable, error);
	g_object_unref (file);
	if (stream == NULL)
		return NULL;

	pixbuf = gdk_pixbuf_new_from_stream_at_scale (G_INPUT_STREAM (stream),
	                                              size, size, TRUE,
	                                              cancellable, error);
	g_object_unref (stream);

	return pixbuf;
}

static GdkPixbuf *
art_load_data_uri (const gchar   *art_url,
                   gint           size,
                   GCancellable  *cancellable,
                   GError       **error)
{
	const gchar *comma, *payload;
	gsize header_len, payload_len;
	gboolean is_base64 = FALSE;
	GBytes *bytes = NULL;
	GdkPixbuf *pixbuf;

	comma = strchr (art_url + 5, ',');
	if (comma == NULL) {
		g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
		             "Malformed data URI for artwork");
		return NULL;
	}

	header_len = (gsize) (comma - (art_url + 5));
	if (header_len >= 7 &&
	    g_ascii_strncasecmp (comma - 7, ";base64", 7) == 0)
		is_base64 = TRUE;

	payload = comma + 1;
	payload_len = strlen (payload);
	if (payload_len == 0) {
		g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
		             "Empty data URI for artwork");
		return NULL;
	}

	if (is_base64) {
		guchar *decoded;
		gsize decoded_len = 0;

		if (payload_len > ((gsize) MC_ART_MAX_BYTES / 3 + 1) * 4) {
			g_set_error (error, G_IO_ERROR, G_IO_ERROR_MESSAGE_TOO_LARGE,
			             "Artwork data URI exceeds size limit");
			return NULL;
		}

		decoded = g_base64_decode (payload, &decoded_len);
		if (decoded == NULL || decoded_len == 0) {
			g_free (decoded);
			g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
			             "Could not decode base64 artwork");
			return NULL;
		}

		bytes = g_bytes_new_take (decoded, decoded_len);
	}
	else {
		if (payload_len > (gsize) MC_ART_MAX_BYTES * 3) {
			g_set_error (error, G_IO_ERROR, G_IO_ERROR_MESSAGE_TOO_LARGE,
			             "Artwork data URI exceeds size limit");
			return NULL;
		}

		bytes = g_uri_unescape_bytes (payload, -1, NULL, error);
		if (bytes == NULL)
			return NULL;

		if (g_bytes_get_size (bytes) > MC_ART_MAX_BYTES) {
			g_bytes_unref (bytes);
			g_set_error (error, G_IO_ERROR, G_IO_ERROR_MESSAGE_TOO_LARGE,
			             "Artwork data URI exceeds size limit");
			return NULL;
		}
	}

	pixbuf = art_scale_bytes (bytes, size, cancellable, error);
	g_bytes_unref (bytes);

	return pixbuf;
}

/*
 * Task data for asynchronous artwork loading.
 */
typedef struct {
	gchar  *art_url;
	gint    size;
	GBytes *downloaded;
} ArtRequest;

static void
art_request_free (gpointer data)
{
	ArtRequest *request = data;

	g_free (request->art_url);
	g_clear_pointer (&request->downloaded, g_bytes_unref);
	g_free (request);
}

static void
art_task_complete (GTask *task, GdkPixbuf *pixbuf, GError *error)
{
	if (pixbuf != NULL) {
		g_clear_error (&error);
		g_task_return_pointer (task, pixbuf, g_object_unref);
	}
	else if (error != NULL) {
		g_task_return_error (task, error);
	}
	else {
		g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_FAILED,
		                         "Could not load the artwork");
	}
}

/*
 * Worker thread for file:// and data: URIs.
 */
static void
art_load_local_thread (GTask        *task,
                       gpointer      source_object,
                       gpointer      task_data,
                       GCancellable *cancellable)
{
	ArtRequest *request = task_data;
	GdkPixbuf *pixbuf = NULL;
	GError *error = NULL;

	(void) source_object;

	if (g_task_return_error_if_cancelled (task))
		return;

	if (g_str_has_prefix (request->art_url, "file://"))
		pixbuf = art_load_file (request->art_url, request->size,
		                        cancellable, &error);
	else if (g_str_has_prefix (request->art_url, "data:"))
		pixbuf = art_load_data_uri (request->art_url, request->size,
		                            cancellable, &error);
	else
		g_set_error (&error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
		             "Unsupported artwork uri: %s", request->art_url);

	art_task_complete (task, pixbuf, error);
}

/*
 * Worker thread: decode downloaded HTTP bytes and persist the scaled
 * PNG thumbnail to the disk cache only if decoding succeeds.
 */
static void
art_decode_and_cache_thread (GTask        *task,
                             gpointer      source_object,
                             gpointer      task_data,
                             GCancellable *cancellable)
{
	ArtRequest *request = task_data;
	GdkPixbuf *pixbuf = NULL;
	GError *error = NULL;

	(void) source_object;

	if (g_task_return_error_if_cancelled (task))
		return;

	pixbuf = art_scale_bytes (request->downloaded, request->size,
	                          cancellable, &error);
	if (pixbuf != NULL)
		art_cache_save (request->art_url, request->size, pixbuf);

	art_task_complete (task, pixbuf, error);
}

/*
 * Bounded async streaming reader for HTTP artwork (runs on the main loop).
 */
typedef struct {
	GTask        *task;
	GInputStream *stream;
	GByteArray   *buf;
} ArtReadState;

static void
art_read_state_free (ArtReadState *state)
{
	if (state->stream != NULL) {
		g_input_stream_close_async (state->stream, G_PRIORITY_DEFAULT,
		                            NULL, NULL, NULL);
		g_object_unref (state->stream);
	}
	if (state->buf != NULL)
		g_byte_array_unref (state->buf);
	g_free (state);
}

static void
art_http_read_chunk (GObject      *source,
                     GAsyncResult *result,
                     gpointer      user_data)
{
	GInputStream *stream = G_INPUT_STREAM (source);
	ArtReadState *state = user_data;
	GTask *task = state->task;
	ArtRequest *request = g_task_get_task_data (task);
	GBytes *chunk;
	GError *error = NULL;
	gsize len;

	chunk = g_input_stream_read_bytes_finish (stream, result, &error);
	if (chunk == NULL) {
		art_read_state_free (state);
		art_task_complete (task, NULL, error);
		g_object_unref (task);
		return;
	}

	len = g_bytes_get_size (chunk);
	if (len == 0) {
		g_bytes_unref (chunk);

		if (state->buf->len == 0) {
			art_read_state_free (state);
			g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
			                         "Empty HTTP artwork response");
			g_object_unref (task);
			return;
		}

		request->downloaded = g_byte_array_free_to_bytes (state->buf);
		state->buf = NULL;
		art_read_state_free (state);

		g_task_run_in_thread (task, art_decode_and_cache_thread);
		g_object_unref (task);
		return;
	}

	if (state->buf->len > MC_ART_MAX_BYTES ||
	    len > MC_ART_MAX_BYTES - state->buf->len) {
		g_bytes_unref (chunk);
		art_read_state_free (state);
		g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_MESSAGE_TOO_LARGE,
		                         "Artwork response exceeds %u bytes",
		                         (guint) MC_ART_MAX_BYTES);
		g_object_unref (task);
		return;
	}

	g_byte_array_append (state->buf, g_bytes_get_data (chunk, NULL), (guint) len);
	g_bytes_unref (chunk);

	g_input_stream_read_bytes_async (state->stream, MC_ART_READ_CHUNK_SIZE,
	                                 G_PRIORITY_DEFAULT,
	                                 g_task_get_cancellable (task),
	                                 art_http_read_chunk, state);
}

static void
art_http_sent (GObject      *source,
               GAsyncResult *result,
               gpointer      user_data)
{
	SoupSession *session = SOUP_SESSION (source);
	GTask *task = G_TASK (user_data);
	SoupMessage *message;
	GInputStream *stream;
	GError *error = NULL;
	guint status;
	goffset content_length;
	ArtReadState *state;

	stream = soup_session_send_finish (session, result, &error);
	if (stream == NULL) {
		art_task_complete (task, NULL, error);
		g_object_unref (task);
		return;
	}

	message = soup_session_get_async_result_message (session, result);
	status = (message != NULL) ? soup_message_get_status (message) : 0;
	if (!SOUP_STATUS_IS_SUCCESSFUL (status)) {
		g_input_stream_close_async (stream, G_PRIORITY_DEFAULT, NULL, NULL, NULL);
		g_object_unref (stream);
		g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_FAILED,
		                         "HTTP %u fetching artwork", status);
		g_object_unref (task);
		return;
	}

	content_length = soup_message_headers_get_content_length (
			soup_message_get_response_headers (message));
	if (content_length > MC_ART_MAX_BYTES) {
		g_input_stream_close_async (stream, G_PRIORITY_DEFAULT, NULL, NULL, NULL);
		g_object_unref (stream);
		g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_MESSAGE_TOO_LARGE,
		                         "Artwork Content-Length exceeds %u bytes",
		                         (guint) MC_ART_MAX_BYTES);
		g_object_unref (task);
		return;
	}

	state = g_new0 (ArtReadState, 1);
	state->task = task;
	state->stream = stream;
	state->buf = g_byte_array_new ();

	g_input_stream_read_bytes_async (state->stream, MC_ART_READ_CHUNK_SIZE,
	                                 G_PRIORITY_DEFAULT,
	                                 g_task_get_cancellable (task),
	                                 art_http_read_chunk, state);
}

/*
 * Worker thread for remote cache lookup before starting an HTTP fetch.
 */
static void
art_cache_lookup_thread (GTask        *cache_task,
                         gpointer      source_object,
                         gpointer      task_data,
                         GCancellable *cancellable)
{
	ArtRequest *request = task_data;
	GdkPixbuf *pixbuf = NULL;
	gchar *path;

	(void) source_object;
	(void) cancellable;

	if (g_task_return_error_if_cancelled (cache_task))
		return;

	path = art_cache_path (request->art_url, request->size);
	if (g_file_test (path, G_FILE_TEST_IS_REGULAR)) {
		pixbuf = gdk_pixbuf_new_from_file_at_scale (path, request->size,
		                                            request->size, TRUE, NULL);
		if (pixbuf == NULL)
			g_unlink (path);
	}
	g_free (path);

	g_task_return_pointer (cache_task, pixbuf,
	                       pixbuf != NULL ? g_object_unref : NULL);
}

/*
 * Main-thread continuation after disk cache lookup.
 */
static void
art_cache_lookup_done (GObject      *source,
                       GAsyncResult *result,
                       gpointer      user_data)
{
	GTask *task = G_TASK (user_data);
	ArtRequest *request = g_task_get_task_data (task);
	GdkPixbuf *pixbuf;
	SoupMessage *message;
	GError *error = NULL;

	(void) source;

	pixbuf = g_task_propagate_pointer (G_TASK (result), &error);
	if (error != NULL) {
		art_task_complete (task, NULL, error);
		g_object_unref (task);
		return;
	}

	if (g_task_return_error_if_cancelled (task)) {
		g_clear_object (&pixbuf);
		g_object_unref (task);
		return;
	}

	if (pixbuf != NULL) {
		art_task_complete (task, pixbuf, NULL);
		g_object_unref (task);
		return;
	}

	message = soup_message_new (SOUP_METHOD_GET, request->art_url);
	if (message == NULL) {
		g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
		                         "Invalid artwork uri: %s", request->art_url);
		g_object_unref (task);
		return;
	}

	soup_session_send_async (art_get_session (), message, G_PRIORITY_DEFAULT,
	                         g_task_get_cancellable (task),
	                         art_http_sent, task);
	g_object_unref (message);
}

/*
 * Load the artwork of an "mpris:artUrl" at the requested size. The
 * completion callback receives a scaled #GdkPixbuf, or an error when
 * the artwork could not be loaded. The owner object is kept alive
 * until the completion callback has run.
 */
void
multimedia_art_get_async (gpointer             owner,
                          const gchar         *art_url,
                          gint                 size,
                          GCancellable        *cancellable,
                          GAsyncReadyCallback  callback,
                          gpointer             user_data)
{
	ArtRequest *request;
	GTask *task;

	task = g_task_new (owner, cancellable, callback, user_data);

	if (art_url == NULL || *art_url == '\0' || size <= 0) {
		g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
		                         "Invalid artwork request");
		g_object_unref (task);
		return;
	}

	request = g_new0 (ArtRequest, 1);
	request->art_url = g_strdup (art_url);
	request->size = size;
	g_task_set_task_data (task, request, art_request_free);

	if (g_str_has_prefix (art_url, "http://") ||
	    g_str_has_prefix (art_url, "https://")) {
		ArtRequest *cache_req = g_new0 (ArtRequest, 1);
		GTask *cache_task;

		cache_req->art_url = g_strdup (art_url);
		cache_req->size = size;

		cache_task = g_task_new (NULL, cancellable,
		                         art_cache_lookup_done, task);
		g_task_set_task_data (cache_task, cache_req, art_request_free);
		g_task_run_in_thread (cache_task, art_cache_lookup_thread);
		g_object_unref (cache_task);
		return;
	}

	if (g_str_has_prefix (art_url, "file://") ||
	    g_str_has_prefix (art_url, "data:")) {
		g_task_run_in_thread (task, art_load_local_thread);
		g_object_unref (task);
		return;
	}

	g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
	                         "Unsupported artwork uri: %s", art_url);
	g_object_unref (task);
}

/*
 * Finish a multimedia_art_get_async() operation. Returns a full
 * reference to the scaled pixbuf, or NULL with the error set.
 */
GdkPixbuf *
multimedia_art_get_finish (GAsyncResult  *result,
                           GError       **error)
{
	return g_task_propagate_pointer (G_TASK (result), error);
}
