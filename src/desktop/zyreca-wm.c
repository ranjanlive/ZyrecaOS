#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <assert.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <getopt.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

#include <wayland-server-core.h>
#include <libinput.h>
#include <wlr/backend.h>
#include <wlr/backend/libinput.h>
#include <wlr/render/allocator.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_input_device.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_subcompositor.h>
#include <wlr/types/wlr_xcursor_manager.h>
#include <wlr/types/wlr_xdg_decoration_v1.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/box.h>
#include <wlr/util/log.h>
#include <xkbcommon/xkbcommon.h>

#include "zyreca_theme.h"

enum zyreca_cursor_mode {
	ZYRECA_CURSOR_PASSTHROUGH,
	ZYRECA_CURSOR_MOVE,
	ZYRECA_CURSOR_RESIZE,
};

struct zyreca_server {
	struct wl_display *wl_display;
	struct wlr_backend *backend;
	struct wlr_renderer *renderer;
	struct wlr_allocator *allocator;
	struct wlr_scene *scene;
	struct wlr_scene_output_layout *scene_layout;

	/* Distinct visual scene layers (bottom -> top) */
	struct wlr_scene_tree *layer_bg;
	struct wlr_scene_tree *layer_bottom;
	struct wlr_scene_tree *layer_windows;
	struct wlr_scene_tree *layer_top;
	struct wlr_scene_tree *layer_overlay;

	struct wlr_xdg_shell *xdg_shell;
	struct wl_listener new_xdg_toplevel;
	struct wl_listener new_xdg_popup;
	struct wl_list toplevels;

	struct wlr_xdg_decoration_manager_v1 *xdg_deco_mgr;
	struct wl_listener new_xdg_deco;

	struct wlr_layer_shell_v1 *layer_shell;
	struct wl_listener new_layer_surface;
	struct wl_list layer_surfaces;

	struct wlr_cursor *cursor;
	struct wlr_xcursor_manager *cursor_mgr;
	struct wlr_surface *prev_pointer_surface;
	struct wl_listener cursor_motion;
	struct wl_listener cursor_motion_absolute;
	struct wl_listener cursor_button;
	struct wl_listener cursor_axis;
	struct wl_listener cursor_frame;

	struct wlr_seat *seat;
	struct wl_listener new_input;
	struct wl_listener request_cursor;
	struct wl_listener request_set_selection;
	struct wl_list keyboards;

	enum zyreca_cursor_mode cursor_mode;
	struct zyreca_toplevel *grabbed_toplevel;
	double grab_x, grab_y;
	struct wlr_box grab_geobox;
	uint32_t resize_edges;

	struct wlr_output_layout *output_layout;
	struct wl_list outputs;
	struct wl_listener new_output;
};

struct zyreca_output {
	struct wl_list link;
	struct zyreca_server *server;
	struct wlr_output *wlr_output;
	struct wlr_scene_rect *bg_rect;
	struct wlr_scene_rect *accent_line;
	struct wlr_box usable_area;

	struct wl_listener frame;
	struct wl_listener request_state;
	struct wl_listener destroy;
};

struct zyreca_toplevel {
	struct wl_list link;
	struct zyreca_server *server;
	struct wlr_xdg_toplevel *xdg_toplevel;

	/* Container frame tree holds borders + titlebar + client surface tree */
	struct wlr_scene_tree *frame_tree;
	struct wlr_scene_tree *content_tree;
	struct wlr_scene_rect *border_top;
	struct wlr_scene_rect *border_bottom;
	struct wlr_scene_rect *border_left;
	struct wlr_scene_rect *border_right;
	struct wlr_scene_rect *title_bar;
	struct wlr_scene_rect *close_btn;

	int x, y;
	int width, height;
	bool maximized;
	struct wlr_box saved_geo;

	struct wl_listener map;
	struct wl_listener unmap;
	struct wl_listener commit;
	struct wl_listener destroy;
	struct wl_listener request_move;
	struct wl_listener request_resize;
	struct wl_listener request_maximize;
	struct wl_listener request_fullscreen;
};

struct zyreca_popup {
	struct wlr_xdg_popup *xdg_popup;
	struct wl_listener commit;
	struct wl_listener destroy;
};

struct zyreca_layer_surface {
	struct wl_list link;
	struct zyreca_server *server;
	struct wlr_layer_surface_v1 *layer_surface;
	struct wlr_scene_layer_surface_v1 *scene_layer;
	bool mapped;

	struct wl_listener map;
	struct wl_listener unmap;
	struct wl_listener commit;
	struct wl_listener destroy;
};

struct zyreca_keyboard {
	struct wl_list link;
	struct zyreca_server *server;
	struct wlr_keyboard *wlr_keyboard;

	struct wl_listener modifiers;
	struct wl_listener key;
	struct wl_listener destroy;
};

static const float COLOR_BG[4]     = { 0.039f, 0.039f, 0.047f, 1.0f };
static const float COLOR_LIME[4]   = { 0.776f, 0.957f, 0.196f, 1.0f };
static const float COLOR_TITLE[4]  = { 0.085f, 0.085f, 0.098f, 1.0f };
static const float COLOR_DIM[4]    = { 0.180f, 0.180f, 0.200f, 1.0f };
static const float COLOR_CLOSE[4]  = { 0.900f, 0.260f, 0.280f, 1.0f };

static void spawn_cmd(const char *cmd) {
	pid_t pid = fork();
	if (pid == 0) {
		setsid();
		execl("/bin/sh", "/bin/sh", "-c", cmd, (void *)NULL);
		_exit(127);
	}
}

static struct wlr_scene_tree *tree_for_layer(struct zyreca_server *server,
		enum zwlr_layer_shell_v1_layer layer) {
	switch (layer) {
	case ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND:
		return server->layer_bg;
	case ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM:
		return server->layer_bottom;
	case ZWLR_LAYER_SHELL_V1_LAYER_TOP:
		return server->layer_top;
	case ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY:
		return server->layer_overlay;
	}
	return server->layer_top;
}

static void arrange_layers(struct zyreca_server *server, struct zyreca_output *output) {
	struct wlr_box full_area = {0};
	wlr_output_effective_resolution(output->wlr_output, &full_area.width, &full_area.height);
	struct wlr_box usable = full_area;

	/* Arrange exclusive zones first (layers TOP -> BOTTOM -> BG -> OVERLAY) */
	enum zwlr_layer_shell_v1_layer order[4] = {
		ZWLR_LAYER_SHELL_V1_LAYER_TOP,
		ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM,
		ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND,
		ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
	};

	for (int pass = 0; pass < 2; pass++) {
		for (int l = 0; l < 4; l++) {
			struct zyreca_layer_surface *ls;
			wl_list_for_each(ls, &server->layer_surfaces, link) {
				if (ls->layer_surface->output != output->wlr_output) continue;
				if (ls->layer_surface->current.layer != order[l]) continue;
				bool exclusive = ls->layer_surface->current.exclusive_zone > 0;
				if ((pass == 0 && !exclusive) || (pass == 1 && exclusive)) continue;
				wlr_scene_layer_surface_v1_configure(ls->scene_layer, &full_area, &usable);
			}
		}
	}
	output->usable_area = usable;
}

static void update_toplevel_chrome(struct zyreca_toplevel *tl, bool active) {
	struct wlr_box geo = {0};
	wlr_xdg_surface_get_geometry(tl->xdg_toplevel->base, &geo);
	int w = geo.width > 0 ? geo.width : (tl->width > 0 ? tl->width : 640);
	int h = geo.height > 0 ? geo.height : (tl->height > 0 ? tl->height : 420);
	tl->width = w;
	tl->height = h;

	const int b = ZYRECA_BORDER_WIDTH;
	const int th = ZYRECA_TITLEBAR_H;
	const float *bcol = active ? COLOR_LIME : COLOR_DIM;

	wlr_scene_rect_set_color(tl->border_top, bcol);
	wlr_scene_rect_set_color(tl->border_bottom, bcol);
	wlr_scene_rect_set_color(tl->border_left, bcol);
	wlr_scene_rect_set_color(tl->border_right, bcol);

	wlr_scene_rect_set_size(tl->title_bar, w, th);
	wlr_scene_node_set_position(&tl->title_bar->node, 0, -th);

	wlr_scene_rect_set_size(tl->close_btn, 14, 14);
	wlr_scene_node_set_position(&tl->close_btn->node, w - 22, -th + 7);

	wlr_scene_rect_set_size(tl->border_top, w + 2 * b, b);
	wlr_scene_node_set_position(&tl->border_top->node, -b, -th - b);

	wlr_scene_rect_set_size(tl->border_bottom, w + 2 * b, b);
	wlr_scene_node_set_position(&tl->border_bottom->node, -b, h);

	wlr_scene_rect_set_size(tl->border_left, b, h + th);
	wlr_scene_node_set_position(&tl->border_left->node, -b, -th);

	wlr_scene_rect_set_size(tl->border_right, b, h + th);
	wlr_scene_node_set_position(&tl->border_right->node, w, -th);

	wlr_scene_node_set_position(&tl->content_tree->node, -geo.x, -geo.y);
}

static void focus_toplevel(struct zyreca_toplevel *toplevel, struct wlr_surface *surface) {
	if (toplevel == NULL) return;
	struct zyreca_server *server = toplevel->server;
	struct wlr_seat *seat = server->seat;
	struct wlr_surface *prev_surface = seat->keyboard_state.focused_surface;

	if (prev_surface == surface) return;

	if (prev_surface) {
		struct wlr_xdg_toplevel *prev_tl = wlr_xdg_toplevel_try_from_wlr_surface(prev_surface);
		if (prev_tl) {
			wlr_xdg_toplevel_set_activated(prev_tl, false);
			struct zyreca_toplevel *other;
			wl_list_for_each(other, &server->toplevels, link) {
				if (other->xdg_toplevel == prev_tl) {
					update_toplevel_chrome(other, false);
					break;
				}
			}
		}
	}

	wlr_scene_node_raise_to_top(&toplevel->frame_tree->node);
	wl_list_remove(&toplevel->link);
	wl_list_insert(&server->toplevels, &toplevel->link);
	wlr_xdg_toplevel_set_activated(toplevel->xdg_toplevel, true);
	update_toplevel_chrome(toplevel, true);

	struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(seat);
	if (keyboard != NULL) {
		wlr_seat_keyboard_notify_enter(seat, toplevel->xdg_toplevel->base->surface,
			keyboard->keycodes, keyboard->num_keycodes, &keyboard->modifiers);
	}
}

static void focus_layer_surface_if_needed(struct zyreca_layer_surface *ls) {
	if (!ls->mapped) return;
	if (ls->layer_surface->current.keyboard_interactive !=
			ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE) {
		struct wlr_keyboard *kb = wlr_seat_get_keyboard(ls->server->seat);
		if (kb) {
			wlr_seat_keyboard_notify_enter(ls->server->seat, ls->layer_surface->surface,
				kb->keycodes, kb->num_keycodes, &kb->modifiers);
		}
	}
}

static void tile_windows(struct zyreca_server *server) {
	int count = wl_list_length(&server->toplevels);
	if (count == 0) return;

	struct zyreca_output *out = NULL;
	if (!wl_list_empty(&server->outputs)) {
		out = wl_container_of(server->outputs.next, out, link);
	}
	if (!out) return;

	struct wlr_box area = out->usable_area;
	if (area.width <= 0 || area.height <= 0) {
		wlr_output_effective_resolution(out->wlr_output, &area.width, &area.height);
	}

	const int gap = ZYRECA_GAP_PX;
	const int th = ZYRECA_TITLEBAR_H;
	int i = 0;
	int cols = count > 1 ? 2 : 1;
	int rows = (count + cols - 1) / cols;
	int cell_w = (area.width - gap * (cols + 1)) / cols;
	int cell_h = (area.height - gap * (rows + 1)) / rows;

	struct zyreca_toplevel *tl;
	wl_list_for_each(tl, &server->toplevels, link) {
		int r = i / cols;
		int c = i % cols;
		int wx = area.x + gap + c * (cell_w + gap);
		int wy = area.y + gap + r * (cell_h + gap) + th;
		int cw = cell_w - 2 * ZYRECA_BORDER_WIDTH;
		int ch = cell_h - th - 2 * ZYRECA_BORDER_WIDTH;
		if (cw < 200) cw = 200;
		if (ch < 140) ch = 140;
		tl->x = wx;
		tl->y = wy;
		tl->maximized = false;
		wlr_scene_node_set_position(&tl->frame_tree->node, tl->x, tl->y);
		wlr_xdg_toplevel_set_size(tl->xdg_toplevel, cw, ch);
		update_toplevel_chrome(tl, i == 0);
		i++;
	}
}

static void toggle_maximize_toplevel(struct zyreca_toplevel *tl) {
	struct zyreca_server *server = tl->server;
	if (wl_list_empty(&server->outputs)) return;
	struct zyreca_output *out = wl_container_of(server->outputs.next, out, link);
	struct wlr_box area = out->usable_area;

	if (!tl->maximized) {
		tl->saved_geo.x = tl->x;
		tl->saved_geo.y = tl->y;
		tl->saved_geo.width = tl->width;
		tl->saved_geo.height = tl->height;
		tl->maximized = true;
		tl->x = area.x + ZYRECA_BORDER_WIDTH;
		tl->y = area.y + ZYRECA_TITLEBAR_H + ZYRECA_BORDER_WIDTH;
		wlr_scene_node_set_position(&tl->frame_tree->node, tl->x, tl->y);
		wlr_xdg_toplevel_set_size(tl->xdg_toplevel,
			area.width - 2 * ZYRECA_BORDER_WIDTH,
			area.height - ZYRECA_TITLEBAR_H - 2 * ZYRECA_BORDER_WIDTH);
	} else {
		tl->maximized = false;
		tl->x = tl->saved_geo.x;
		tl->y = tl->saved_geo.y;
		wlr_scene_node_set_position(&tl->frame_tree->node, tl->x, tl->y);
		wlr_xdg_toplevel_set_size(tl->xdg_toplevel,
			tl->saved_geo.width > 120 ? tl->saved_geo.width : 760,
			tl->saved_geo.height > 100 ? tl->saved_geo.height : 480);
	}
	update_toplevel_chrome(tl, true);
}

static bool handle_keybinding(struct zyreca_server *server, uint32_t mods, xkb_keysym_t sym) {
	bool super_or_alt = (mods & (WLR_MODIFIER_LOGO | WLR_MODIFIER_ALT)) != 0;
	bool ctrl_alt = ((mods & WLR_MODIFIER_CTRL) && (mods & WLR_MODIFIER_ALT));

	if (ctrl_alt && sym == XKB_KEY_BackSpace) {
		wl_display_terminate(server->wl_display);
		return true;
	}
	if (!super_or_alt) return false;

	switch (sym) {
	case XKB_KEY_Return:
		spawn_cmd("foot");
		return true;
	case XKB_KEY_d:
	case XKB_KEY_D:
	case XKB_KEY_space:
		spawn_cmd("zyreca-launcher");
		return true;
	case XKB_KEY_t:
	case XKB_KEY_T:
		tile_windows(server);
		return true;
	case XKB_KEY_m:
	case XKB_KEY_M:
	case XKB_KEY_F10:
		if (!wl_list_empty(&server->toplevels)) {
			struct zyreca_toplevel *tl = wl_container_of(server->toplevels.next, tl, link);
			toggle_maximize_toplevel(tl);
		}
		return true;
	case XKB_KEY_q:
	case XKB_KEY_Q:
	case XKB_KEY_F4:
		if (!wl_list_empty(&server->toplevels)) {
			struct zyreca_toplevel *tl = wl_container_of(server->toplevels.next, tl, link);
			wlr_xdg_toplevel_send_close(tl->xdg_toplevel);
		}
		return true;
	case XKB_KEY_Tab:
	case XKB_KEY_F1:
		if (wl_list_length(&server->toplevels) >= 2) {
			struct zyreca_toplevel *next_tl = wl_container_of(server->toplevels.prev, next_tl, link);
			focus_toplevel(next_tl, next_tl->xdg_toplevel->base->surface);
		}
		return true;
	case XKB_KEY_Escape:
		if ((mods & WLR_MODIFIER_SHIFT)) {
			wl_display_terminate(server->wl_display);
			return true;
		}
		return false;
	default:
		return false;
	}
}

static void keyboard_handle_modifiers(struct wl_listener *listener, void *data) {
	(void)data;
	struct zyreca_keyboard *kb = wl_container_of(listener, kb, modifiers);
	wlr_seat_set_keyboard(kb->server->seat, kb->wlr_keyboard);
	wlr_seat_keyboard_notify_modifiers(kb->server->seat, &kb->wlr_keyboard->modifiers);
}

static void keyboard_handle_key(struct wl_listener *listener, void *data) {
	struct zyreca_keyboard *kb = wl_container_of(listener, kb, key);
	struct zyreca_server *server = kb->server;
	struct wlr_keyboard_key_event *event = data;
	struct wlr_seat *seat = server->seat;

	uint32_t keycode = event->keycode + 8;
	const xkb_keysym_t *syms = NULL;
	int nsyms = kb->wlr_keyboard->xkb_state
		? xkb_state_key_get_syms(kb->wlr_keyboard->xkb_state, keycode, &syms)
		: 0;

	bool handled = false;
	uint32_t mods = wlr_keyboard_get_modifiers(kb->wlr_keyboard);
	if (event->state == WL_KEYBOARD_KEY_STATE_PRESSED) {
		for (int i = 0; i < nsyms; i++) {
			if (syms[i] == XKB_KEY_Escape && server->cursor_mode != ZYRECA_CURSOR_PASSTHROUGH) {
				server->cursor_mode = ZYRECA_CURSOR_PASSTHROUGH;
				server->grabbed_toplevel = NULL;
			}
			if (handle_keybinding(server, mods, syms[i])) {
				handled = true;
				break;
			}
		}
	}

	if (!handled) {
		wlr_seat_set_keyboard(seat, kb->wlr_keyboard);
		wlr_seat_keyboard_notify_key(seat, event->time_msec, event->keycode, event->state);
	}
}

static void keyboard_handle_destroy(struct wl_listener *listener, void *data) {
	(void)data;
	struct zyreca_keyboard *kb = wl_container_of(listener, kb, destroy);
	wl_list_remove(&kb->modifiers.link);
	wl_list_remove(&kb->key.link);
	wl_list_remove(&kb->destroy.link);
	wl_list_remove(&kb->link);
	free(kb);
}

static void server_new_keyboard(struct zyreca_server *server, struct wlr_input_device *device) {
	struct wlr_keyboard *wlr_keyboard = wlr_keyboard_from_input_device(device);
	struct zyreca_keyboard *kb = calloc(1, sizeof(*kb));
	kb->server = server;
	kb->wlr_keyboard = wlr_keyboard;

	struct xkb_context *context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	if (context) {
		struct xkb_keymap *keymap = xkb_keymap_new_from_names(context, NULL, XKB_KEYMAP_COMPILE_NO_FLAGS);
		if (keymap) {
			wlr_keyboard_set_keymap(wlr_keyboard, keymap);
			xkb_keymap_unref(keymap);
		} else {
			wlr_log(WLR_ERROR, "xkb_keymap_new_from_names failed");
		}
		xkb_context_unref(context);
	} else {
		wlr_log(WLR_ERROR, "xkb_context_new failed");
	}
	wlr_keyboard_set_repeat_info(wlr_keyboard, 25, 450);

	kb->modifiers.notify = keyboard_handle_modifiers;
	wl_signal_add(&wlr_keyboard->events.modifiers, &kb->modifiers);
	kb->key.notify = keyboard_handle_key;
	wl_signal_add(&wlr_keyboard->events.key, &kb->key);
	kb->destroy.notify = keyboard_handle_destroy;
	wl_signal_add(&device->events.destroy, &kb->destroy);

	wlr_seat_set_keyboard(server->seat, kb->wlr_keyboard);
	wl_list_insert(&server->keyboards, &kb->link);
}

static void server_new_input(struct wl_listener *listener, void *data) {
	struct zyreca_server *server = wl_container_of(listener, server, new_input);
	struct wlr_input_device *device = data;
	wlr_log(WLR_INFO, "Input attached: %s (type=%d)",
		device->name ? device->name : "unknown", (int)device->type);
	switch (device->type) {
	case WLR_INPUT_DEVICE_KEYBOARD:
		server_new_keyboard(server, device);
		break;
	case WLR_INPUT_DEVICE_POINTER:
		if (wlr_input_device_is_libinput(device)) {
			struct libinput_device *ldev = wlr_libinput_get_device_handle(device);
			if (ldev && libinput_device_config_tap_get_finger_count(ldev) > 0) {
				libinput_device_config_tap_set_enabled(ldev, LIBINPUT_CONFIG_TAP_ENABLED);
				libinput_device_config_dwt_set_enabled(ldev, LIBINPUT_CONFIG_DWT_ENABLED);
			}
		}
		wlr_cursor_attach_input_device(server->cursor, device);
		break;
	case WLR_INPUT_DEVICE_TOUCH:
		wlr_cursor_attach_input_device(server->cursor, device);
		break;
	default:
		break;
	}
	uint32_t caps = WL_SEAT_CAPABILITY_POINTER;
	if (!wl_list_empty(&server->keyboards)) {
		caps |= WL_SEAT_CAPABILITY_KEYBOARD;
	}
	wlr_seat_set_capabilities(server->seat, caps);
}

static void seat_request_cursor(struct wl_listener *listener, void *data) {
	struct zyreca_server *server = wl_container_of(listener, server, request_cursor);
	struct wlr_seat_pointer_request_set_cursor_event *event = data;
	if (server->seat->pointer_state.focused_client == event->seat_client) {
		wlr_cursor_set_surface(server->cursor, event->surface, event->hotspot_x, event->hotspot_y);
	}
}

static void seat_request_set_selection(struct wl_listener *listener, void *data) {
	struct zyreca_server *server = wl_container_of(listener, server, request_set_selection);
	struct wlr_seat_request_set_selection_event *event = data;
	wlr_seat_set_selection(server->seat, event->source, event->serial);
}

static struct zyreca_toplevel *toplevel_at(struct zyreca_server *server,
		double lx, double ly, struct wlr_surface **surface, double *sx, double *sy, bool *in_title, bool *in_close) {
	*surface = NULL;
	if (in_title) *in_title = false;
	if (in_close) *in_close = false;

	struct wlr_scene_node *node = wlr_scene_node_at(&server->scene->tree.node, lx, ly, sx, sy);
	if (!node) return NULL;

	if (node->type == WLR_SCENE_NODE_BUFFER) {
		struct wlr_scene_buffer *scene_buffer = wlr_scene_buffer_from_node(node);
		struct wlr_scene_surface *scene_surface = wlr_scene_surface_try_from_buffer(scene_buffer);
		if (scene_surface) {
			*surface = scene_surface->surface;
		}
	}

	struct wlr_scene_tree *tree = node->parent;
	while (tree && tree->node.data == NULL) {
		tree = tree->node.parent;
	}
	if (!tree || !tree->node.data) return NULL;

	struct zyreca_toplevel *tl = tree->node.data;
	if (in_title && ly >= tl->y - ZYRECA_TITLEBAR_H && ly < tl->y) {
		*in_title = true;
		if (in_close && lx >= tl->x + tl->width - 26 && lx <= tl->x + tl->width - 4) {
			*in_close = true;
		}
	}
	return tl;
}

static void reset_cursor_mode(struct zyreca_server *server) {
	server->cursor_mode = ZYRECA_CURSOR_PASSTHROUGH;
	server->grabbed_toplevel = NULL;
}

static void begin_interactive(struct zyreca_toplevel *tl, enum zyreca_cursor_mode mode, uint32_t edges) {
	struct zyreca_server *server = tl->server;
	server->grabbed_toplevel = tl;
	server->cursor_mode = mode;
	if (mode == ZYRECA_CURSOR_MOVE) {
		server->grab_x = server->cursor->x - tl->x;
		server->grab_y = server->cursor->y - tl->y;
	} else {
		struct wlr_box geo = {0};
		wlr_xdg_surface_get_geometry(tl->xdg_toplevel->base, &geo);
		double bx = tl->x + ((edges & WLR_EDGE_RIGHT) ? geo.width : 0);
		double by = tl->y + ((edges & WLR_EDGE_BOTTOM) ? geo.height : 0);
		server->grab_x = server->cursor->x - bx;
		server->grab_y = server->cursor->y - by;
		server->grab_geobox = geo;
		server->grab_geobox.x += tl->x;
		server->grab_geobox.y += tl->y;
		server->resize_edges = edges;
	}
}

static void process_cursor_motion(struct zyreca_server *server, uint32_t time) {
	if (server->cursor_mode == ZYRECA_CURSOR_MOVE && server->grabbed_toplevel) {
		struct zyreca_toplevel *tl = server->grabbed_toplevel;
		tl->x = (int)(server->cursor->x - server->grab_x);
		tl->y = (int)(server->cursor->y - server->grab_y);
		wlr_scene_node_set_position(&tl->frame_tree->node, tl->x, tl->y);
		return;
	} else if (server->cursor_mode == ZYRECA_CURSOR_RESIZE && server->grabbed_toplevel) {
		struct zyreca_toplevel *tl = server->grabbed_toplevel;
		double bx = server->cursor->x - server->grab_x;
		double by = server->cursor->y - server->grab_y;
		int new_left = server->grab_geobox.x;
		int new_right = server->grab_geobox.x + server->grab_geobox.width;
		int new_top = server->grab_geobox.y;
		int new_bottom = server->grab_geobox.y + server->grab_geobox.height;

		if (server->resize_edges & WLR_EDGE_TOP) {
			new_top = (int)by;
			if (new_top >= new_bottom - 120) new_top = new_bottom - 120;
		} else if (server->resize_edges & WLR_EDGE_BOTTOM) {
			new_bottom = (int)by;
			if (new_bottom <= new_top + 120) new_bottom = new_top + 120;
		}
		if (server->resize_edges & WLR_EDGE_LEFT) {
			new_left = (int)bx;
			if (new_left >= new_right - 160) new_left = new_right - 160;
		} else if (server->resize_edges & WLR_EDGE_RIGHT) {
			new_right = (int)bx;
			if (new_right <= new_left + 160) new_right = new_left + 160;
		}
		tl->x = new_left;
		tl->y = new_top;
		wlr_scene_node_set_position(&tl->frame_tree->node, tl->x, tl->y);
		wlr_xdg_toplevel_set_size(tl->xdg_toplevel, new_right - new_left, new_bottom - new_top);
		return;
	}

	double sx = 0, sy = 0;
	struct wlr_surface *surface = NULL;
	toplevel_at(server, server->cursor->x, server->cursor->y, &surface, &sx, &sy, NULL, NULL);
	if (surface != server->prev_pointer_surface) {
		server->prev_pointer_surface = surface;
		if (server->cursor_mgr) {
			wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
		}
	}
	if (!surface) {
		if (server->cursor_mgr) {
			wlr_cursor_set_xcursor(server->cursor, server->cursor_mgr, "default");
		}
		wlr_seat_pointer_clear_focus(server->seat);
	} else {
		wlr_seat_pointer_notify_enter(server->seat, surface, sx, sy);
		wlr_seat_pointer_notify_motion(server->seat, time, sx, sy);
	}
}

static void server_cursor_motion(struct wl_listener *listener, void *data) {
	struct zyreca_server *server = wl_container_of(listener, server, cursor_motion);
	struct wlr_pointer_motion_event *ev = data;
	wlr_cursor_move(server->cursor, &ev->pointer->base, ev->delta_x, ev->delta_y);
	process_cursor_motion(server, ev->time_msec);
}

static void server_cursor_motion_absolute(struct wl_listener *listener, void *data) {
	struct zyreca_server *server = wl_container_of(listener, server, cursor_motion_absolute);
	struct wlr_pointer_motion_absolute_event *ev = data;
	wlr_cursor_warp_absolute(server->cursor, &ev->pointer->base, ev->x, ev->y);
	process_cursor_motion(server, ev->time_msec);
}

static void server_cursor_button(struct wl_listener *listener, void *data) {
	struct zyreca_server *server = wl_container_of(listener, server, cursor_button);
	struct wlr_pointer_button_event *ev = data;

	if (ev->state == WL_POINTER_BUTTON_STATE_RELEASED) {
		reset_cursor_mode(server);
		wlr_seat_pointer_notify_button(server->seat, ev->time_msec, ev->button, ev->state);
		return;
	}

	double sx = 0, sy = 0;
	bool in_title = false, in_close = false;
	struct wlr_surface *surface = NULL;
	struct zyreca_toplevel *tl = toplevel_at(server, server->cursor->x, server->cursor->y,
		&surface, &sx, &sy, &in_title, &in_close);

	if (tl) {
		focus_toplevel(tl, tl->xdg_toplevel->base->surface);
		if (in_close) {
			wlr_xdg_toplevel_send_close(tl->xdg_toplevel);
			return;
		}
		struct wlr_keyboard *kb = wlr_seat_get_keyboard(server->seat);
		uint32_t mods = kb ? wlr_keyboard_get_modifiers(kb) : 0;
		if (in_title || (mods & (WLR_MODIFIER_ALT | WLR_MODIFIER_LOGO))) {
			if (ev->button == 0x110 /* BTN_LEFT */) {
				begin_interactive(tl, ZYRECA_CURSOR_MOVE, 0);
				return;
			} else if (ev->button == 0x111 /* BTN_RIGHT */) {
				begin_interactive(tl, ZYRECA_CURSOR_RESIZE, WLR_EDGE_BOTTOM | WLR_EDGE_RIGHT);
				return;
			}
		}
	} else if (surface) {
		struct wlr_layer_surface_v1 *ls = wlr_layer_surface_v1_try_from_wlr_surface(surface);
		if (ls && ls->current.keyboard_interactive != ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE) {
			struct wlr_keyboard *kb = wlr_seat_get_keyboard(server->seat);
			if (kb) {
				wlr_seat_keyboard_notify_enter(server->seat, surface,
					kb->keycodes, kb->num_keycodes, &kb->modifiers);
			}
		}
	}

	wlr_seat_pointer_notify_button(server->seat, ev->time_msec, ev->button, ev->state);
}

static void server_cursor_axis(struct wl_listener *listener, void *data) {
	struct zyreca_server *server = wl_container_of(listener, server, cursor_axis);
	struct wlr_pointer_axis_event *ev = data;
	wlr_seat_pointer_notify_axis(server->seat, ev->time_msec, ev->orientation,
		ev->delta, ev->delta_discrete, ev->source, ev->relative_direction);
}

static void server_cursor_frame(struct wl_listener *listener, void *data) {
	(void)data;
	struct zyreca_server *server = wl_container_of(listener, server, cursor_frame);
	wlr_seat_pointer_notify_frame(server->seat);
}

static const char *volatile g_wm_stage = "boot";

static void crash_handler(int sig, siginfo_t *si, void *uctx) {
	void *pc = NULL;
#if defined(__x86_64__) && defined(REG_RIP)
	if (uctx) {
		ucontext_t *uc = (ucontext_t *)uctx;
		pc = (void *)(uintptr_t)uc->uc_mcontext.gregs[REG_RIP];
	}
#endif
	Dl_info info = {0};
	if (pc) dladdr(pc, &info);
	char msg[512];
	int n = snprintf(msg, sizeof(msg),
		"zyreca-wm FATAL signal=%d stage=%s addr=%p pc=%p (%s:%s+%p)\n",
		sig, g_wm_stage, si ? si->si_addr : NULL, pc,
		info.dli_fname ? info.dli_fname : "?",
		info.dli_sname ? info.dli_sname : "?",
		(pc && info.dli_saddr) ? (void *)((uintptr_t)pc - (uintptr_t)info.dli_saddr) : NULL);
	if (n > 0) {
		(void)!write(STDERR_FILENO, msg, (size_t)n);
		int fd = open("/tmp/zyreca-wm-crash.log", O_WRONLY | O_CREAT | O_TRUNC, 0644);
		if (fd >= 0) {
			(void)!write(fd, msg, (size_t)n);
			close(fd);
		}
	}
	_exit(128 + sig);
}

static void output_frame(struct wl_listener *listener, void *data) {
	(void)data;
	struct zyreca_output *output = wl_container_of(listener, output, frame);
	struct wlr_scene_output *scene_output = wlr_scene_get_scene_output(
		output->server->scene, output->wlr_output);
	if (!scene_output) return;
	wlr_scene_output_commit(scene_output, NULL);

	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	wlr_scene_output_send_frame_done(scene_output, &now);
}

static void output_request_state(struct wl_listener *listener, void *data) {
	struct zyreca_output *output = wl_container_of(listener, output, request_state);
	const struct wlr_output_event_request_state *ev = data;
	wlr_output_commit_state(output->wlr_output, ev->state);

	int w = 0, h = 0;
	wlr_output_effective_resolution(output->wlr_output, &w, &h);
	if (w > 0 && h > 0) {
		wlr_scene_rect_set_size(output->bg_rect, w, h);
		wlr_scene_rect_set_size(output->accent_line, w, 2);
		arrange_layers(output->server, output);
	}
}

static void output_destroy(struct wl_listener *listener, void *data) {
	(void)data;
	struct zyreca_output *output = wl_container_of(listener, output, destroy);
	wl_list_remove(&output->frame.link);
	wl_list_remove(&output->request_state.link);
	wl_list_remove(&output->destroy.link);
	wl_list_remove(&output->link);
	free(output);
}

static void server_new_output(struct wl_listener *listener, void *data) {
	struct zyreca_server *server = wl_container_of(listener, server, new_output);
	struct wlr_output *wlr_output = data;

	g_wm_stage = "output_init_render";
	if (!wlr_output_init_render(wlr_output, server->allocator, server->renderer)) {
		wlr_log(WLR_ERROR, "Failed to init output render on %s", wlr_output->name);
		return;
	}
	struct wlr_output_state state;
	wlr_output_state_init(&state);
	wlr_output_state_set_enabled(&state, true);
	struct wlr_output_mode *mode = wlr_output_preferred_mode(wlr_output);
	if (mode) wlr_output_state_set_mode(&state, mode);
	if (!wlr_output_commit_state(wlr_output, &state)) {
		wlr_log(WLR_ERROR, "Failed initial modeset commit on %s", wlr_output->name);
		wlr_output_state_finish(&state);
		return;
	}
	wlr_output_state_finish(&state);

	struct zyreca_output *output = calloc(1, sizeof(*output));
	output->wlr_output = wlr_output;
	output->server = server;

	int ow = 1280, oh = 800;
	wlr_output_effective_resolution(wlr_output, &ow, &oh);
	if (ow <= 0) ow = 1280;
	if (oh <= 0) oh = 800;
	output->usable_area.width = ow;
	output->usable_area.height = oh;

	output->bg_rect = wlr_scene_rect_create(server->layer_bg, ow, oh, COLOR_BG);
	output->accent_line = wlr_scene_rect_create(server->layer_bg, ow, 2, COLOR_LIME);

	output->frame.notify = output_frame;
	wl_signal_add(&wlr_output->events.frame, &output->frame);
	output->request_state.notify = output_request_state;
	wl_signal_add(&wlr_output->events.request_state, &output->request_state);
	output->destroy.notify = output_destroy;
	wl_signal_add(&wlr_output->events.destroy, &output->destroy);

	wl_list_insert(&server->outputs, &output->link);
	struct wlr_output_layout_output *l_out = wlr_output_layout_add_auto(server->output_layout, wlr_output);
	struct wlr_scene_output *s_out = wlr_scene_output_create(server->scene, wlr_output);
	if (l_out && s_out) {
		wlr_scene_output_layout_add_output(server->scene_layout, l_out, s_out);
	}
}

static void xdg_toplevel_map(struct wl_listener *listener, void *data) {
	(void)data;
	struct zyreca_toplevel *tl = wl_container_of(listener, tl, map);
	struct zyreca_server *server = tl->server;

	/* Cascade smartly inside usable screen area */
	int count = wl_list_length(&server->toplevels);
	int sx = 64 + (count % 6) * 28;
	int sy = ZYRECA_BAR_HEIGHT + ZYRECA_TITLEBAR_H + 24 + (count % 6) * 24;
	if (!wl_list_empty(&server->outputs)) {
		struct zyreca_output *out = wl_container_of(server->outputs.next, out, link);
		if (sx < out->usable_area.x + 20) sx = out->usable_area.x + 20 + (count % 5) * 26;
		if (sy < out->usable_area.y + ZYRECA_TITLEBAR_H + 16)
			sy = out->usable_area.y + ZYRECA_TITLEBAR_H + 16 + (count % 5) * 24;
	}
	tl->x = sx;
	tl->y = sy;
	wlr_scene_node_set_position(&tl->frame_tree->node, tl->x, tl->y);
	wlr_scene_node_set_enabled(&tl->frame_tree->node, true);

	wl_list_insert(&server->toplevels, &tl->link);
	update_toplevel_chrome(tl, true);
	focus_toplevel(tl, tl->xdg_toplevel->base->surface);
}

static void xdg_toplevel_unmap(struct wl_listener *listener, void *data) {
	(void)data;
	struct zyreca_toplevel *tl = wl_container_of(listener, tl, unmap);
	if (tl == tl->server->grabbed_toplevel) reset_cursor_mode(tl->server);
	wlr_scene_node_set_enabled(&tl->frame_tree->node, false);
	wl_list_remove(&tl->link);
	wl_list_init(&tl->link);

	if (!wl_list_empty(&tl->server->toplevels)) {
		struct zyreca_toplevel *next = wl_container_of(tl->server->toplevels.next, next, link);
		focus_toplevel(next, next->xdg_toplevel->base->surface);
	}
}

static void xdg_toplevel_commit(struct wl_listener *listener, void *data) {
	(void)data;
	struct zyreca_toplevel *tl = wl_container_of(listener, tl, commit);
	if (tl->xdg_toplevel->base->initial_commit) {
		wlr_xdg_toplevel_set_size(tl->xdg_toplevel, 780, 480);
		wlr_xdg_surface_schedule_configure(tl->xdg_toplevel->base);
	} else {
		bool active = (tl->server->seat->keyboard_state.focused_surface ==
			tl->xdg_toplevel->base->surface);
		update_toplevel_chrome(tl, active);
	}
}

static void xdg_toplevel_destroy(struct wl_listener *listener, void *data) {
	(void)data;
	struct zyreca_toplevel *tl = wl_container_of(listener, tl, destroy);
	if (tl == tl->server->grabbed_toplevel) reset_cursor_mode(tl->server);
	wl_list_remove(&tl->map.link);
	wl_list_remove(&tl->unmap.link);
	wl_list_remove(&tl->commit.link);
	wl_list_remove(&tl->destroy.link);
	wl_list_remove(&tl->request_move.link);
	wl_list_remove(&tl->request_resize.link);
	wl_list_remove(&tl->request_maximize.link);
	wl_list_remove(&tl->request_fullscreen.link);
	wl_list_remove(&tl->link);
	wlr_scene_node_destroy(&tl->frame_tree->node);
	free(tl);
}

static void xdg_toplevel_request_move(struct wl_listener *listener, void *data) {
	(void)data;
	struct zyreca_toplevel *tl = wl_container_of(listener, tl, request_move);
	begin_interactive(tl, ZYRECA_CURSOR_MOVE, 0);
}

static void xdg_toplevel_request_resize(struct wl_listener *listener, void *data) {
	struct zyreca_toplevel *tl = wl_container_of(listener, tl, request_resize);
	struct wlr_xdg_toplevel_resize_event *ev = data;
	begin_interactive(tl, ZYRECA_CURSOR_RESIZE, ev->edges);
}

static void xdg_toplevel_request_maximize(struct wl_listener *listener, void *data) {
	(void)data;
	struct zyreca_toplevel *tl = wl_container_of(listener, tl, request_maximize);
	if (tl->xdg_toplevel->base->initialized) {
		toggle_maximize_toplevel(tl);
	}
}

static void xdg_toplevel_request_fullscreen(struct wl_listener *listener, void *data) {
	(void)data;
	struct zyreca_toplevel *tl = wl_container_of(listener, tl, request_fullscreen);
	if (tl->xdg_toplevel->base->initialized) {
		wlr_xdg_surface_schedule_configure(tl->xdg_toplevel->base);
	}
}

static void server_new_xdg_toplevel(struct wl_listener *listener, void *data) {
	struct zyreca_server *server = wl_container_of(listener, server, new_xdg_toplevel);
	struct wlr_xdg_toplevel *xdg_tl = data;

	struct zyreca_toplevel *tl = calloc(1, sizeof(*tl));
	tl->server = server;
	tl->xdg_toplevel = xdg_tl;
	wl_list_init(&tl->link);

	tl->frame_tree = wlr_scene_tree_create(server->layer_windows);
	tl->frame_tree->node.data = tl;
	wlr_scene_node_set_enabled(&tl->frame_tree->node, false);

	tl->title_bar = wlr_scene_rect_create(tl->frame_tree, 640, ZYRECA_TITLEBAR_H, COLOR_TITLE);
	tl->close_btn = wlr_scene_rect_create(tl->frame_tree, 14, 14, COLOR_CLOSE);
	tl->border_top = wlr_scene_rect_create(tl->frame_tree, 640, 2, COLOR_LIME);
	tl->border_bottom = wlr_scene_rect_create(tl->frame_tree, 640, 2, COLOR_LIME);
	tl->border_left = wlr_scene_rect_create(tl->frame_tree, 2, 420, COLOR_LIME);
	tl->border_right = wlr_scene_rect_create(tl->frame_tree, 2, 420, COLOR_LIME);

	tl->content_tree = wlr_scene_xdg_surface_create(tl->frame_tree, xdg_tl->base);
	xdg_tl->base->data = tl->content_tree;

	tl->map.notify = xdg_toplevel_map;
	wl_signal_add(&xdg_tl->base->surface->events.map, &tl->map);
	tl->unmap.notify = xdg_toplevel_unmap;
	wl_signal_add(&xdg_tl->base->surface->events.unmap, &tl->unmap);
	tl->commit.notify = xdg_toplevel_commit;
	wl_signal_add(&xdg_tl->base->surface->events.commit, &tl->commit);
	tl->destroy.notify = xdg_toplevel_destroy;
	wl_signal_add(&xdg_tl->events.destroy, &tl->destroy);
	tl->request_move.notify = xdg_toplevel_request_move;
	wl_signal_add(&xdg_tl->events.request_move, &tl->request_move);
	tl->request_resize.notify = xdg_toplevel_request_resize;
	wl_signal_add(&xdg_tl->events.request_resize, &tl->request_resize);
	tl->request_maximize.notify = xdg_toplevel_request_maximize;
	wl_signal_add(&xdg_tl->events.request_maximize, &tl->request_maximize);
	tl->request_fullscreen.notify = xdg_toplevel_request_fullscreen;
	wl_signal_add(&xdg_tl->events.request_fullscreen, &tl->request_fullscreen);
}

static void xdg_popup_commit(struct wl_listener *listener, void *data) {
	(void)data;
	struct zyreca_popup *popup = wl_container_of(listener, popup, commit);
	if (popup->xdg_popup->base->initial_commit) {
		wlr_xdg_surface_schedule_configure(popup->xdg_popup->base);
	}
}

static void xdg_popup_destroy(struct wl_listener *listener, void *data) {
	(void)data;
	struct zyreca_popup *popup = wl_container_of(listener, popup, destroy);
	wl_list_remove(&popup->commit.link);
	wl_list_remove(&popup->destroy.link);
	free(popup);
}

static void server_new_xdg_popup(struct wl_listener *listener, void *data) {
	(void)listener;
	struct wlr_xdg_popup *xdg_popup = data;
	struct zyreca_popup *popup = calloc(1, sizeof(*popup));
	popup->xdg_popup = xdg_popup;

	struct wlr_xdg_surface *parent = wlr_xdg_surface_try_from_wlr_surface(xdg_popup->parent);
	struct wlr_scene_tree *parent_tree = parent ? parent->data : NULL;
	if (parent_tree) {
		xdg_popup->base->data = wlr_scene_xdg_surface_create(parent_tree, xdg_popup->base);
	}
	popup->commit.notify = xdg_popup_commit;
	wl_signal_add(&xdg_popup->base->surface->events.commit, &popup->commit);
	popup->destroy.notify = xdg_popup_destroy;
	wl_signal_add(&xdg_popup->events.destroy, &popup->destroy);
}

static void server_new_xdg_deco(struct wl_listener *listener, void *data) {
	(void)listener;
	struct wlr_xdg_toplevel_decoration_v1 *deco = data;
	wlr_xdg_toplevel_decoration_v1_set_mode(deco, WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
}

static void layer_surface_map(struct wl_listener *listener, void *data) {
	(void)data;
	struct zyreca_layer_surface *ls = wl_container_of(listener, ls, map);
	ls->mapped = true;
	if (ls->layer_surface->output) {
		struct zyreca_output *out;
		wl_list_for_each(out, &ls->server->outputs, link) {
			if (out->wlr_output == ls->layer_surface->output) {
				arrange_layers(ls->server, out);
				break;
			}
		}
	}
	focus_layer_surface_if_needed(ls);
}

static void layer_surface_unmap(struct wl_listener *listener, void *data) {
	(void)data;
	struct zyreca_layer_surface *ls = wl_container_of(listener, ls, unmap);
	ls->mapped = false;
	if (ls->layer_surface->output) {
		struct zyreca_output *out;
		wl_list_for_each(out, &ls->server->outputs, link) {
			if (out->wlr_output == ls->layer_surface->output) {
				arrange_layers(ls->server, out);
				break;
			}
		}
	}
	if (!wl_list_empty(&ls->server->toplevels)) {
		struct zyreca_toplevel *tl = wl_container_of(ls->server->toplevels.next, tl, link);
		focus_toplevel(tl, tl->xdg_toplevel->base->surface);
	}
}

static void layer_surface_commit(struct wl_listener *listener, void *data) {
	(void)data;
	struct zyreca_layer_surface *ls = wl_container_of(listener, ls, commit);
	if (!ls->layer_surface->output && !wl_list_empty(&ls->server->outputs)) {
		struct zyreca_output *out = wl_container_of(ls->server->outputs.next, out, link);
		ls->layer_surface->output = out->wlr_output;
	}
	if (!ls->layer_surface->output) return;

	if (ls->layer_surface->initial_commit || ls->layer_surface->pending.committed != 0) {
		struct zyreca_output *out;
		wl_list_for_each(out, &ls->server->outputs, link) {
			if (out->wlr_output == ls->layer_surface->output) {
				arrange_layers(ls->server, out);
				break;
			}
		}
	}
}

static void layer_surface_destroy(struct wl_listener *listener, void *data) {
	(void)data;
	struct zyreca_layer_surface *ls = wl_container_of(listener, ls, destroy);
	wl_list_remove(&ls->map.link);
	wl_list_remove(&ls->unmap.link);
	wl_list_remove(&ls->commit.link);
	wl_list_remove(&ls->destroy.link);
	wl_list_remove(&ls->link);
	free(ls);
}

static void server_new_layer_surface(struct wl_listener *listener, void *data) {
	struct zyreca_server *server = wl_container_of(listener, server, new_layer_surface);
	struct wlr_layer_surface_v1 *layer_surface = data;

	if (!layer_surface->output && !wl_list_empty(&server->outputs)) {
		struct zyreca_output *out = wl_container_of(server->outputs.next, out, link);
		layer_surface->output = out->wlr_output;
	}
	if (!layer_surface->output) {
		wlr_layer_surface_v1_destroy(layer_surface);
		return;
	}

	struct zyreca_layer_surface *ls = calloc(1, sizeof(*ls));
	ls->server = server;
	ls->layer_surface = layer_surface;
	struct wlr_scene_tree *parent = tree_for_layer(server, layer_surface->pending.layer);
	ls->scene_layer = wlr_scene_layer_surface_v1_create(parent, layer_surface);
	wl_list_insert(&server->layer_surfaces, &ls->link);

	ls->map.notify = layer_surface_map;
	wl_signal_add(&layer_surface->surface->events.map, &ls->map);
	ls->unmap.notify = layer_surface_unmap;
	wl_signal_add(&layer_surface->surface->events.unmap, &ls->unmap);
	ls->commit.notify = layer_surface_commit;
	wl_signal_add(&layer_surface->surface->events.commit, &ls->commit);
	ls->destroy.notify = layer_surface_destroy;
	wl_signal_add(&layer_surface->events.destroy, &ls->destroy);
}

int main(int argc, char *argv[]) {
	struct sigaction sa = {0};
	sa.sa_sigaction = crash_handler;
	sa.sa_flags = SA_SIGINFO | SA_RESETHAND;
	sigaction(SIGSEGV, &sa, NULL);
	sigaction(SIGABRT, &sa, NULL);
	sigaction(SIGBUS, &sa, NULL);
	sigaction(SIGFPE, &sa, NULL);

	/* Ensure musl worker threads (Mesa u_queue, libinput) have 4 MiB stacks instead of 128 KiB */
	pthread_attr_t pattr;
	if (pthread_attr_init(&pattr) == 0) {
		pthread_attr_setstacksize(&pattr, 4 * 1024 * 1024);
		pthread_setattr_default_np(&pattr);
		pthread_attr_destroy(&pattr);
	}

	wlr_log_init(WLR_INFO, NULL);
	signal(SIGCHLD, SIG_IGN);

	const char *startup_cmd = "zyreca-bar & zyreca-dock &";
	int c;
	while ((c = getopt(argc, argv, "s:h")) != -1) {
		switch (c) {
		case 's':
			startup_cmd = optarg;
			break;
		default:
			printf("Usage: %s [-s startup_command]\n", argv[0]);
			return 0;
		}
	}

	struct zyreca_server server = {0};
	g_wm_stage = "wl_display_create";
	server.wl_display = wl_display_create();
	g_wm_stage = "wlr_backend_autocreate";
	server.backend = wlr_backend_autocreate(wl_display_get_event_loop(server.wl_display), NULL);
	if (!server.backend) {
		fprintf(stderr, "zyreca-wm: failed to create wlr_backend (ensure seatd is running)\n");
		return 1;
	}

	g_wm_stage = "wlr_renderer_autocreate";
	server.renderer = wlr_renderer_autocreate(server.backend);
	if (!server.renderer) {
		fprintf(stderr, "zyreca-wm: failed to create wlr_renderer\n");
		return 1;
	}
	wlr_renderer_init_wl_display(server.renderer, server.wl_display);

	g_wm_stage = "wlr_allocator_autocreate";
	server.allocator = wlr_allocator_autocreate(server.backend, server.renderer);
	if (!server.allocator) {
		fprintf(stderr, "zyreca-wm: failed to create wlr_allocator\n");
		return 1;
	}

	wlr_compositor_create(server.wl_display, 5, server.renderer);
	wlr_subcompositor_create(server.wl_display);
	wlr_data_device_manager_create(server.wl_display);

	server.output_layout = wlr_output_layout_create(server.wl_display);
	wl_list_init(&server.outputs);
	server.new_output.notify = server_new_output;
	wl_signal_add(&server.backend->events.new_output, &server.new_output);

	server.scene = wlr_scene_create();
	server.scene_layout = wlr_scene_attach_output_layout(server.scene, server.output_layout);

	server.layer_bg      = wlr_scene_tree_create(&server.scene->tree);
	server.layer_bottom  = wlr_scene_tree_create(&server.scene->tree);
	server.layer_windows = wlr_scene_tree_create(&server.scene->tree);
	server.layer_top     = wlr_scene_tree_create(&server.scene->tree);
	server.layer_overlay = wlr_scene_tree_create(&server.scene->tree);

	wl_list_init(&server.toplevels);
	server.xdg_shell = wlr_xdg_shell_create(server.wl_display, 3);
	server.new_xdg_toplevel.notify = server_new_xdg_toplevel;
	wl_signal_add(&server.xdg_shell->events.new_toplevel, &server.new_xdg_toplevel);
	server.new_xdg_popup.notify = server_new_xdg_popup;
	wl_signal_add(&server.xdg_shell->events.new_popup, &server.new_xdg_popup);

	server.xdg_deco_mgr = wlr_xdg_decoration_manager_v1_create(server.wl_display);
	server.new_xdg_deco.notify = server_new_xdg_deco;
	wl_signal_add(&server.xdg_deco_mgr->events.new_toplevel_decoration, &server.new_xdg_deco);

	wl_list_init(&server.layer_surfaces);
	server.layer_shell = wlr_layer_shell_v1_create(server.wl_display, 4);
	server.new_layer_surface.notify = server_new_layer_surface;
	wl_signal_add(&server.layer_shell->events.new_surface, &server.new_layer_surface);

	server.cursor = wlr_cursor_create();
	wlr_cursor_attach_output_layout(server.cursor, server.output_layout);
	server.cursor_mgr = wlr_xcursor_manager_create(NULL, 24);
	if (server.cursor_mgr) {
		wlr_xcursor_manager_load(server.cursor_mgr, 1);
	}
	server.cursor_mode = ZYRECA_CURSOR_PASSTHROUGH;

	server.cursor_motion.notify = server_cursor_motion;
	wl_signal_add(&server.cursor->events.motion, &server.cursor_motion);
	server.cursor_motion_absolute.notify = server_cursor_motion_absolute;
	wl_signal_add(&server.cursor->events.motion_absolute, &server.cursor_motion_absolute);
	server.cursor_button.notify = server_cursor_button;
	wl_signal_add(&server.cursor->events.button, &server.cursor_button);
	server.cursor_axis.notify = server_cursor_axis;
	wl_signal_add(&server.cursor->events.axis, &server.cursor_axis);
	server.cursor_frame.notify = server_cursor_frame;
	wl_signal_add(&server.cursor->events.frame, &server.cursor_frame);

	wl_list_init(&server.keyboards);
	server.new_input.notify = server_new_input;
	wl_signal_add(&server.backend->events.new_input, &server.new_input);
	server.seat = wlr_seat_create(server.wl_display, "seat0");
	server.request_cursor.notify = seat_request_cursor;
	wl_signal_add(&server.seat->events.request_set_cursor, &server.request_cursor);
	server.request_set_selection.notify = seat_request_set_selection;
	wl_signal_add(&server.seat->events.request_set_selection, &server.request_set_selection);

	g_wm_stage = "wlr_backend_start";
	const char *socket = wl_display_add_socket_auto(server.wl_display);
	if (!socket || !wlr_backend_start(server.backend)) {
		wlr_backend_destroy(server.backend);
		wl_display_destroy(server.wl_display);
		return 1;
	}

	if (server.cursor_mgr) {
		wlr_cursor_warp(server.cursor, NULL, 640.0, 400.0);
		wlr_cursor_set_xcursor(server.cursor, server.cursor_mgr, "default");
	}

	setenv("WAYLAND_DISPLAY", socket, true);
	g_wm_stage = "spawn_startup";
	if (startup_cmd && startup_cmd[0]) {
		spawn_cmd(startup_cmd);
	}

	wlr_log(WLR_INFO, "ZyrecaOS Compositor running on WAYLAND_DISPLAY=%s", socket);
	fflush(stderr);
	g_wm_stage = "event_loop";
	wl_display_run(server.wl_display);
	g_wm_stage = "shutdown";

	wl_display_destroy_clients(server.wl_display);
	wlr_scene_node_destroy(&server.scene->tree.node);
	wlr_xcursor_manager_destroy(server.cursor_mgr);
	wlr_cursor_destroy(server.cursor);
	wlr_allocator_destroy(server.allocator);
	wlr_renderer_destroy(server.renderer);
	wlr_backend_destroy(server.backend);
	wl_display_destroy(server.wl_display);
	return 0;
}
