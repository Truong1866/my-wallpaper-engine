#pragma once

#include <glib-object.h>
#include <stdint.h>

#ifdef __GI_SCANNER__
#include "dmabuf_content.h"
#else
typedef struct _GweDmaBufContent GweDmaBufContent;
#endif

G_BEGIN_DECLS

#define GWE_TYPE_FRAME_CLIENT (gwe_frame_client_get_type ())
G_DECLARE_FINAL_TYPE (GweFrameClient, gwe_frame_client, GWE, FRAME_CLIENT, GObject)

/**
 * gwe_frame_client_new:
 * @content: (nullable) (transfer none): optional #GweDmaBufContent to update on the GLib main thread
 *
 * Creates a Unix-socket IPC client that communicates with `gwe-daemon`, receives
 * DMA-BUF frames via `SCM_RIGHTS`, marshals texture updates onto the GLib main
 * thread, and sends `FRAME_RELEASE` back to the daemon.
 *
 * Returns: (transfer full): a new #GweFrameClient
 */
GweFrameClient *gwe_frame_client_new (GweDmaBufContent *content);

/**
 * gwe_frame_client_connect_socket:
 * @self: a #GweFrameClient
 * @socket_path: path to the `gwe-daemon` Unix domain socket
 * @error: (nullable): return location for a #GError
 *
 * Returns: %TRUE on success
 */
gboolean gwe_frame_client_connect_socket (GweFrameClient  *self,
                                          const gchar     *socket_path,
                                          GError         **error);

/**
 * gwe_frame_client_set_video:
 * @self: a #GweFrameClient
 * @video_path: absolute path to the video file
 * @error: (nullable): return location for a #GError
 *
 * Returns: %TRUE on success
 */
gboolean gwe_frame_client_set_video (GweFrameClient  *self,
                                     const gchar     *video_path,
                                     GError         **error);

/**
 * gwe_frame_client_start:
 * @self: a #GweFrameClient
 * @error: (nullable): return location for a #GError
 *
 * Starts playback on the daemon and bumps the local generation to reject stale frames.
 *
 * Returns: %TRUE on success
 */
gboolean gwe_frame_client_start (GweFrameClient  *self,
                                 GError         **error);

/**
 * gwe_frame_client_stop:
 * @self: a #GweFrameClient
 * @error: (nullable): return location for a #GError
 *
 * Stops playback on the daemon (keeping the daemon process alive) and clears the content.
 *
 * Returns: %TRUE on success
 */
gboolean gwe_frame_client_stop (GweFrameClient  *self,
                                GError         **error);

/**
 * gwe_frame_client_shutdown_daemon:
 * @self: a #GweFrameClient
 * @error: (nullable): return location for a #GError
 *
 * Requests the daemon process to terminate cleanly.
 *
 * Returns: %TRUE on success
 */
gboolean gwe_frame_client_shutdown_daemon (GweFrameClient  *self,
                                           GError         **error);

/**
 * gwe_frame_client_disconnect:
 * @self: a #GweFrameClient
 *
 * Closes the socket and joins the background reader thread cleanly.
 */
void gwe_frame_client_disconnect (GweFrameClient *self);

/**
 * gwe_frame_client_is_connected:
 * @self: a #GweFrameClient
 *
 * Returns: %TRUE if connected to `gwe-daemon`
 */
gboolean gwe_frame_client_is_connected (GweFrameClient *self);

G_END_DECLS
