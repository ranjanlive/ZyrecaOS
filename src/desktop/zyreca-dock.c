#define _GNU_SOURCE
#include <cairo.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#include <wayland-client.h>

#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "zyreca_theme.h"

#define ZYRECA_BTN_LEFT 0x110u
#define DOCK_WIDTH 420
#define DOCK_MARGIN_BOTTOM 8
#define DOCK_SHM_SLOTS 2
#define DOCK_NUM_ITEMS 5

struct dock_item {
	const char *label;
	const char *const *argv;
};

static const char *const CMD_APPS[] = { "zyreca-launcher", NULL };
static const char *const CMD_TERM[] = { "foot", NULL };
static const char *const CMD_MON[] = { "foot", "-e", "htop", NULL };
static const char *const CMD_FILES[] = {
	"foot", "-e", "sh", "-c", "zyreca-info; echo \"Press Enter...\"; read _", NULL
};
static const char *const CMD_POWER[] = { "zyreca-launcher", "--power", NULL };

static const struct dock_item DOCK_ITEMS[DOCK_NUM_ITEMS] = {
	{ "Apps",     CMD_APPS },
	{ "Terminal", CMD_TERM },
	{ "Monitor",  CMD_MON },
	{ "Files",    CMD_FILES },
	{ "Power",    CMD_POWER },
};

struct shm_slot {
	struct wl_buffer *wl_buf;
	void *data;
	size_t size;
	int fd;
	int width;
	int height;
	int stride;
	bool busy;
};

struct dock_app {
	struct wl_display *display;
	struct wl_registry *registry;
	struct wl_compositor *compositor;
	uint32_t compositor_ver;
	struct wl_shm *shm;
	struct zwlr_layer_shell_v1 *layer_shell;
	struct wl_seat *seat;
	struct wl_pointer *pointer;
	struct wl_output *output;

	struct wl_surface *surface;
	struct zwlr_layer_surface_v1 *layer_surface;
	struct shm_slot slots[DOCK_SHM_SLOTS];

	int width;
	int height;
	bool configured;
	bool needs_redraw;
	bool running;

	double pointer_x;
	double pointer_y;
	bool pointer_inside;
	int hover_idx;
};

static volatile sig_atomic_t g_stop_signal = 0;

static void handle_stop_sig(int sig) {
	(void)sig;
	g_stop_signal = 1;
}

static void spawn_detached(const char *const argv[]) {
	pid_t pid = fork();
	if (pid < 0) {
		return;
	}
	if (pid == 0) {
		pid_t pid2 = fork();
		if (pid2 < 0) {
			_exit(127);
		}
		if (pid2 == 0) {
			setsid();
			execvp(argv[0], (char *const *)argv);
			_exit(127);
		}
		_exit(0);
	}
	int status = 0;
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
	}
}

static void set_source_hex(cairo_t *cr, uint32_t hex, double alpha_override) {
	double r = (double)((hex >> 24) & 0xFFu) / 255.0;
	double g = (double)((hex >> 16) & 0xFFu) / 255.0;
	double b = (double)((hex >> 8) & 0xFFu) / 255.0;
	double a = (alpha_override >= 0.0) ? alpha_override : ((double)(hex & 0xFFu) / 255.0);
	cairo_set_source_rgba(cr, r, g, b, a);
}

static void rounded_rect_path(cairo_t *cr, double x, double y, double w, double h, double r) {
	static const double pi = 3.14159265358979323846;
	if (w <= 0.0 || h <= 0.0) {
		return;
	}
	if (r > w * 0.5) r = w * 0.5;
	if (r > h * 0.5) r = h * 0.5;
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -0.5 * pi, 0.0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0.0, 0.5 * pi);
	cairo_arc(cr, x + r, y + h - r, r, 0.5 * pi, pi);
	cairo_arc(cr, x + r, y + r, r, pi, 1.5 * pi);
	cairo_close_path(cr);
}

static void buffer_release(void *data, struct wl_buffer *wl_buffer) {
	(void)wl_buffer;
	struct shm_slot *slot = data;
	slot->busy = false;
}

static const struct wl_buffer_listener buffer_listener = {
	.release = buffer_release,
};

static void destroy_shm_slot(struct shm_slot *slot) {
	if (slot->wl_buf) {
		wl_buffer_destroy(slot->wl_buf);
		slot->wl_buf = NULL;
	}
	if (slot->data && slot->data != MAP_FAILED) {
		munmap(slot->data, slot->size);
		slot->data = NULL;
	}
	if (slot->fd >= 0) {
		close(slot->fd);
		slot->fd = -1;
	}
	slot->size = 0;
	slot->width = 0;
	slot->height = 0;
	slot->stride = 0;
	slot->busy = false;
}

static struct shm_slot *acquire_shm_slot(struct dock_app *app, int width, int height) {
	if (!app->shm || width <= 0 || height <= 0) {
		return NULL;
	}
	struct shm_slot *slot = NULL;
	for (int i = 0; i < DOCK_SHM_SLOTS; i++) {
		if (!app->slots[i].busy) {
			slot = &app->slots[i];
			break;
		}
	}
	if (!slot) {
		slot = &app->slots[0];
	}
	if (slot->wl_buf && slot->width == width && slot->height == height) {
		return slot;
	}

	destroy_shm_slot(slot);

	int stride = cairo_format_stride_for_width(CAIRO_FORMAT_ARGB32, width);
	if (stride <= 0) {
		return NULL;
	}
	size_t size = (size_t)stride * (size_t)height;
	int fd = memfd_create("zyreca-dock-shm", MFD_CLOEXEC);
	if (fd < 0) {
		return NULL;
	}
	if (ftruncate(fd, (off_t)size) < 0) {
		close(fd);
		return NULL;
	}
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (data == MAP_FAILED) {
		close(fd);
		return NULL;
	}
	struct wl_shm_pool *pool = wl_shm_create_pool(app->shm, fd, (int32_t)size);
	if (!pool) {
		munmap(data, size);
		close(fd);
		return NULL;
	}
	struct wl_buffer *buf = wl_shm_pool_create_buffer(
		pool, 0, width, height, stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	if (!buf) {
		munmap(data, size);
		close(fd);
		return NULL;
	}
	wl_buffer_add_listener(buf, &buffer_listener, slot);

	slot->wl_buf = buf;
	slot->data = data;
	slot->size = size;
	slot->fd = fd;
	slot->width = width;
	slot->height = height;
	slot->stride = stride;
	slot->busy = false;
	return slot;
}

static void get_slot_rect(const struct dock_app *app, int idx,
		double *ox, double *oy, double *ow, double *oh) {
	const double pad_x = 12.0;
	const double pad_y = 4.0;
	const double gap = 6.0;
	double inner_w = (double)app->width - 2.0 * pad_x;
	double item_w = (inner_w - gap * (DOCK_NUM_ITEMS - 1)) / (double)DOCK_NUM_ITEMS;
	*ox = pad_x + (double)idx * (item_w + gap);
	*oy = pad_y;
	*ow = item_w;
	*oh = (double)app->height - 2.0 * pad_y;
}

static int find_hover_item(const struct dock_app *app, double px, double py) {
	if (!app->pointer_inside) {
		return -1;
	}
	for (int i = 0; i < DOCK_NUM_ITEMS; i++) {
		double x, y, w, h;
		get_slot_rect(app, i, &x, &y, &w, &h);
		if (px >= x && px <= x + w && py >= y && py <= y + h) {
			return i;
		}
	}
	return -1;
}

static void draw_dock_icon(cairo_t *cr, int idx, double cx, double cy, bool hovered) {
	static const double pi = 3.14159265358979323846;
	uint32_t primary = hovered ? ZYRECA_ACCENT_HEX : ZYRECA_TEXT_HEX;
	uint32_t accent = ZYRECA_ACCENT_HEX;

	cairo_save(cr);
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
	cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);

	switch (idx) {
	case 0: {
		/* Apps: 2x2 rounded grid */
		double sq = 7.0;
		double gap = 3.0;
		double x0 = cx - sq - gap * 0.5;
		double y0 = cy - sq - gap * 0.5;
		for (int r = 0; r < 2; r++) {
			for (int c = 0; c < 2; c++) {
				rounded_rect_path(cr, x0 + c * (sq + gap), y0 + r * (sq + gap), sq, sq, 2.0);
				set_source_hex(cr, (r == 0 && c == 0) ? accent : primary, 0.95);
				cairo_fill(cr);
			}
		}
		break;
	}
	case 1: {
		/* Terminal: rounded frame + >_ prompt */
		double bw = 20.0;
		double bh = 16.0;
		rounded_rect_path(cr, cx - bw * 0.5, cy - bh * 0.5, bw, bh, 3.0);
		set_source_hex(cr, primary, 0.95);
		cairo_set_line_width(cr, 1.6);
		cairo_stroke(cr);

		set_source_hex(cr, accent, 1.0);
		cairo_set_line_width(cr, 1.7);
		cairo_move_to(cr, cx - 5.5, cy - 3.5);
		cairo_line_to(cr, cx - 1.5, cy);
		cairo_line_to(cr, cx - 5.5, cy + 3.5);
		cairo_stroke(cr);

		cairo_move_to(cr, cx + 0.5, cy + 3.5);
		cairo_line_to(cr, cx + 5.5, cy + 3.5);
		cairo_stroke(cr);
		break;
	}
	case 2: {
		/* Monitor: rounded frame + live ECG pulse waveform */
		double bw = 20.0;
		double bh = 16.0;
		rounded_rect_path(cr, cx - bw * 0.5, cy - bh * 0.5, bw, bh, 3.0);
		set_source_hex(cr, primary, 0.9);
		cairo_set_line_width(cr, 1.5);
		cairo_stroke(cr);

		set_source_hex(cr, accent, 1.0);
		cairo_set_line_width(cr, 1.7);
		cairo_move_to(cr, cx - 7.5, cy + 0.5);
		cairo_line_to(cr, cx - 4.0, cy + 0.5);
		cairo_line_to(cr, cx - 1.5, cy - 4.5);
		cairo_line_to(cr, cx + 1.5, cy + 4.5);
		cairo_line_to(cr, cx + 4.0, cy - 1.5);
		cairo_line_to(cr, cx + 7.5, cy - 1.5);
		cairo_stroke(cr);
		break;
	}
	case 3: {
		/* Files / Tree: clean folder + inner branch mark */
		double x = cx - 9.5;
		double y = cy - 7.5;
		cairo_new_sub_path(cr);
		cairo_move_to(cr, x, y + 2.0);
		cairo_line_to(cr, x + 7.0, y + 2.0);
		cairo_line_to(cr, x + 9.0, y + 4.2);
		cairo_line_to(cr, x + 19.0, y + 4.2);
		cairo_line_to(cr, x + 19.0, y + 15.0);
		cairo_line_to(cr, x, y + 15.0);
		cairo_close_path(cr);
		set_source_hex(cr, primary, 0.95);
		cairo_set_line_width(cr, 1.6);
		cairo_stroke(cr);

		set_source_hex(cr, accent, 1.0);
		cairo_set_line_width(cr, 1.5);
		cairo_move_to(cr, cx - 4.5, cy + 0.5);
		cairo_line_to(cr, cx + 4.5, cy + 0.5);
		cairo_move_to(cr, cx - 4.5, cy + 4.0);
		cairo_line_to(cr, cx + 2.0, cy + 4.0);
		cairo_stroke(cr);
		break;
	}
	case 4:
	default: {
		/* Power: open top arc + vertical stem */
		double r = 7.5;
		set_source_hex(cr, hovered ? accent : primary, 0.95);
		cairo_set_line_width(cr, 1.9);
		cairo_new_sub_path(cr);
		cairo_arc(cr, cx, cy + 0.5, r, -0.28 * pi, 1.28 * pi);
		cairo_stroke(cr);

		set_source_hex(cr, accent, 1.0);
		cairo_move_to(cr, cx, cy - r - 1.0);
		cairo_line_to(cr, cx, cy + 0.5);
		cairo_stroke(cr);
		break;
	}
	}

	cairo_restore(cr);
}

static void render_dock(struct dock_app *app) {
	if (!app->configured || app->width <= 0 || app->height <= 0) {
		return;
	}
	struct shm_slot *slot = acquire_shm_slot(app, app->width, app->height);
	if (!slot) {
		return;
	}

	cairo_surface_t *cs = cairo_image_surface_create_for_data(
		(unsigned char *)slot->data, CAIRO_FORMAT_ARGB32,
		slot->width, slot->height, slot->stride);
	cairo_t *cr = cairo_create(cs);

	double w = (double)app->width;
	double h = (double)app->height;

	/* Transparent background outside rounded capsule */
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.0);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

	/* Obsidian capsule #141414 with subtle #C6F432/30% border */
	rounded_rect_path(cr, 1.0, 1.0, w - 2.0, h - 2.0, 16.0);
	set_source_hex(cr, ZYRECA_SURF_HEX, 0.96);
	cairo_fill_preserve(cr);
	set_source_hex(cr, ZYRECA_ACCENT_HEX, 0.30);
	cairo_set_line_width(cr, 1.4);
	cairo_stroke(cr);

	app->hover_idx = find_hover_item(app, app->pointer_x, app->pointer_y);

	for (int i = 0; i < DOCK_NUM_ITEMS; i++) {
		double ix, iy, iw, ih;
		get_slot_rect(app, i, &ix, &iy, &iw, &ih);
		bool hovered = (i == app->hover_idx);

		if (hovered) {
			rounded_rect_path(cr, ix, iy, iw, ih, 10.0);
			set_source_hex(cr, ZYRECA_CARD_HEX, 1.0);
			cairo_fill_preserve(cr);
			set_source_hex(cr, ZYRECA_ACCENT_HEX, 0.65);
			cairo_set_line_width(cr, 1.0);
			cairo_stroke(cr);
		}

		double cx = ix + iw * 0.5;
		double icon_cy = iy + 15.0;
		draw_dock_icon(cr, i, cx, icon_cy, hovered);

		cairo_select_font_face(cr, "DejaVu Sans", CAIRO_FONT_SLANT_NORMAL,
			hovered ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
		cairo_set_font_size(cr, 9.5);
		cairo_text_extents_t ext;
		cairo_text_extents(cr, DOCK_ITEMS[i].label, &ext);
		set_source_hex(cr, hovered ? ZYRECA_ACCENT_HEX : ZYRECA_MUTED_HEX, 1.0);
		cairo_move_to(cr, cx - ext.width * 0.5 - ext.x_bearing, iy + ih - 5.0);
		cairo_show_text(cr, DOCK_ITEMS[i].label);
	}

	cairo_destroy(cr);
	cairo_surface_destroy(cs);

	slot->busy = true;
	wl_surface_attach(app->surface, slot->wl_buf, 0, 0);
	if (app->compositor_ver >= 4) {
		wl_surface_damage_buffer(app->surface, 0, 0, app->width, app->height);
	} else {
		wl_surface_damage(app->surface, 0, 0, app->width, app->height);
	}
	wl_surface_commit(app->surface);
	app->needs_redraw = false;
}

/* --- Wayland listeners --- */

static void layer_surface_configure(void *data, struct zwlr_layer_surface_v1 *ls,
		uint32_t serial, uint32_t width, uint32_t height) {
	struct dock_app *app = data;
	zwlr_layer_surface_v1_ack_configure(ls, serial);
	app->width = (width > 0) ? (int)width : DOCK_WIDTH;
	app->height = (height > 0) ? (int)height : ZYRECA_DOCK_HEIGHT;
	app->configured = true;
	app->needs_redraw = true;
}

static void layer_surface_closed(void *data, struct zwlr_layer_surface_v1 *ls) {
	(void)ls;
	struct dock_app *app = data;
	app->running = false;
}

static const struct zwlr_layer_surface_v1_listener layer_surface_listener = {
	.configure = layer_surface_configure,
	.closed = layer_surface_closed,
};

static void pointer_enter(void *data, struct wl_pointer *pointer, uint32_t serial,
		struct wl_surface *surface, wl_fixed_t sx, wl_fixed_t sy) {
	(void)pointer; (void)serial; (void)surface;
	struct dock_app *app = data;
	app->pointer_inside = true;
	app->pointer_x = wl_fixed_to_double(sx);
	app->pointer_y = wl_fixed_to_double(sy);
	int idx = find_hover_item(app, app->pointer_x, app->pointer_y);
	if (idx != app->hover_idx) {
		app->hover_idx = idx;
		app->needs_redraw = true;
	}
}

static void pointer_leave(void *data, struct wl_pointer *pointer, uint32_t serial,
		struct wl_surface *surface) {
	(void)pointer; (void)serial; (void)surface;
	struct dock_app *app = data;
	app->pointer_inside = false;
	if (app->hover_idx != -1) {
		app->hover_idx = -1;
		app->needs_redraw = true;
	}
}

static void pointer_motion(void *data, struct wl_pointer *pointer, uint32_t time,
		wl_fixed_t sx, wl_fixed_t sy) {
	(void)pointer; (void)time;
	struct dock_app *app = data;
	app->pointer_x = wl_fixed_to_double(sx);
	app->pointer_y = wl_fixed_to_double(sy);
	int idx = find_hover_item(app, app->pointer_x, app->pointer_y);
	if (idx != app->hover_idx) {
		app->hover_idx = idx;
		app->needs_redraw = true;
	}
}

static void pointer_button(void *data, struct wl_pointer *pointer, uint32_t serial,
		uint32_t time, uint32_t button, uint32_t state) {
	(void)pointer; (void)serial; (void)time;
	struct dock_app *app = data;
	if (state != WL_POINTER_BUTTON_STATE_PRESSED || button != ZYRECA_BTN_LEFT) {
		return;
	}
	int idx = find_hover_item(app, app->pointer_x, app->pointer_y);
	if (idx >= 0 && idx < DOCK_NUM_ITEMS) {
		spawn_detached(DOCK_ITEMS[idx].argv);
	}
}

static void pointer_axis(void *data, struct wl_pointer *pointer, uint32_t time,
		uint32_t axis, wl_fixed_t value) {
	(void)data; (void)pointer; (void)time; (void)axis; (void)value;
}

static void pointer_frame(void *data, struct wl_pointer *pointer) {
	(void)data; (void)pointer;
}

static void pointer_axis_source(void *data, struct wl_pointer *pointer, uint32_t axis_source) {
	(void)data; (void)pointer; (void)axis_source;
}

static void pointer_axis_stop(void *data, struct wl_pointer *pointer, uint32_t time, uint32_t axis) {
	(void)data; (void)pointer; (void)time; (void)axis;
}

static void pointer_axis_discrete(void *data, struct wl_pointer *pointer, uint32_t axis, int32_t discrete) {
	(void)data; (void)pointer; (void)axis; (void)discrete;
}

static const struct wl_pointer_listener pointer_listener = {
	.enter = pointer_enter,
	.leave = pointer_leave,
	.motion = pointer_motion,
	.button = pointer_button,
	.axis = pointer_axis,
	.frame = pointer_frame,
	.axis_source = pointer_axis_source,
	.axis_stop = pointer_axis_stop,
	.axis_discrete = pointer_axis_discrete,
};

static void seat_capabilities(void *data, struct wl_seat *seat, uint32_t caps) {
	struct dock_app *app = data;
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !app->pointer) {
		app->pointer = wl_seat_get_pointer(seat);
		if (app->pointer) {
			wl_pointer_add_listener(app->pointer, &pointer_listener, app);
		}
	} else if (!(caps & WL_SEAT_CAPABILITY_POINTER) && app->pointer) {
		wl_pointer_destroy(app->pointer);
		app->pointer = NULL;
	}
}

static void seat_name(void *data, struct wl_seat *seat, const char *name) {
	(void)data; (void)seat; (void)name;
}

static const struct wl_seat_listener seat_listener = {
	.capabilities = seat_capabilities,
	.name = seat_name,
};

static void output_geometry(void *data, struct wl_output *output, int32_t x, int32_t y,
		int32_t pw, int32_t ph, int32_t subpixel, const char *make,
		const char *model, int32_t transform) {
	(void)data; (void)output; (void)x; (void)y; (void)pw; (void)ph;
	(void)subpixel; (void)make; (void)model; (void)transform;
}

static void output_mode(void *data, struct wl_output *output, uint32_t flags,
		int32_t width, int32_t height, int32_t refresh) {
	(void)data; (void)output; (void)flags; (void)width; (void)height; (void)refresh;
}

static void output_done(void *data, struct wl_output *output) {
	(void)data; (void)output;
}

static void output_scale(void *data, struct wl_output *output, int32_t factor) {
	(void)data; (void)output; (void)factor;
}

static void output_name(void *data, struct wl_output *output, const char *name) {
	(void)data; (void)output; (void)name;
}

static void output_description(void *data, struct wl_output *output, const char *desc) {
	(void)data; (void)output; (void)desc;
}

static const struct wl_output_listener output_listener = {
	.geometry = output_geometry,
	.mode = output_mode,
	.done = output_done,
	.scale = output_scale,
	.name = output_name,
	.description = output_description,
};

static void registry_global(void *data, struct wl_registry *reg, uint32_t id,
		const char *iface, uint32_t version) {
	struct dock_app *app = data;
	if (strcmp(iface, wl_compositor_interface.name) == 0) {
		uint32_t bind_ver = version < 4 ? version : 4;
		app->compositor = wl_registry_bind(reg, id, &wl_compositor_interface, bind_ver);
		app->compositor_ver = bind_ver;
	} else if (strcmp(iface, wl_shm_interface.name) == 0) {
		app->shm = wl_registry_bind(reg, id, &wl_shm_interface, 1);
	} else if (strcmp(iface, zwlr_layer_shell_v1_interface.name) == 0) {
		uint32_t bind_ver = version < 4 ? version : 4;
		app->layer_shell = wl_registry_bind(reg, id, &zwlr_layer_shell_v1_interface, bind_ver);
	} else if (strcmp(iface, wl_seat_interface.name) == 0 && !app->seat) {
		uint32_t bind_ver = version < 5 ? version : 5;
		app->seat = wl_registry_bind(reg, id, &wl_seat_interface, bind_ver);
		if (app->seat) {
			wl_seat_add_listener(app->seat, &seat_listener, app);
		}
	} else if (strcmp(iface, wl_output_interface.name) == 0 && !app->output) {
		uint32_t bind_ver = version < 4 ? version : 4;
		app->output = wl_registry_bind(reg, id, &wl_output_interface, bind_ver);
		if (app->output) {
			wl_output_add_listener(app->output, &output_listener, app);
		}
	}
}

static void registry_global_remove(void *data, struct wl_registry *reg, uint32_t id) {
	(void)data; (void)reg; (void)id;
}

static const struct wl_registry_listener registry_listener = {
	.global = registry_global,
	.global_remove = registry_global_remove,
};

static void cleanup_app(struct dock_app *app) {
	for (int i = 0; i < DOCK_SHM_SLOTS; i++) {
		destroy_shm_slot(&app->slots[i]);
	}
	if (app->layer_surface) zwlr_layer_surface_v1_destroy(app->layer_surface);
	if (app->surface) wl_surface_destroy(app->surface);
	if (app->pointer) wl_pointer_destroy(app->pointer);
	if (app->seat) wl_seat_destroy(app->seat);
	if (app->output) wl_output_destroy(app->output);
	if (app->layer_shell) zwlr_layer_shell_v1_destroy(app->layer_shell);
	if (app->shm) wl_shm_destroy(app->shm);
	if (app->compositor) wl_compositor_destroy(app->compositor);
	if (app->registry) wl_registry_destroy(app->registry);
	if (app->display) wl_display_disconnect(app->display);
}

int main(void) {
	struct sigaction sa;
	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = SIG_IGN;
	sa.sa_flags = SA_NOCLDWAIT;
	sigaction(SIGCHLD, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);

	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = handle_stop_sig;
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);

	struct dock_app app;
	memset(&app, 0, sizeof(app));
	for (int i = 0; i < DOCK_SHM_SLOTS; i++) {
		app.slots[i].fd = -1;
	}
	app.hover_idx = -1;
	app.running = true;

	app.display = wl_display_connect(NULL);
	if (!app.display) {
		fprintf(stderr, "zyreca-dock: failed to connect to Wayland display\n");
		return 1;
	}
	app.registry = wl_display_get_registry(app.display);
	wl_registry_add_listener(app.registry, &registry_listener, &app);
	wl_display_roundtrip(app.display);
	wl_display_roundtrip(app.display);

	if (!app.compositor || !app.shm || !app.layer_shell) {
		fprintf(stderr, "zyreca-dock: missing required Wayland globals (compositor/shm/layer_shell)\n");
		cleanup_app(&app);
		return 1;
	}

	app.surface = wl_compositor_create_surface(app.compositor);
	app.layer_surface = zwlr_layer_shell_v1_get_layer_surface(
		app.layer_shell, app.surface, NULL,
		ZWLR_LAYER_SHELL_V1_LAYER_TOP, "zyreca-dock");
	if (!app.surface || !app.layer_surface) {
		fprintf(stderr, "zyreca-dock: failed to create layer surface\n");
		cleanup_app(&app);
		return 1;
	}

	zwlr_layer_surface_v1_set_size(app.layer_surface, DOCK_WIDTH, ZYRECA_DOCK_HEIGHT);
	zwlr_layer_surface_v1_set_anchor(app.layer_surface, ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM);
	zwlr_layer_surface_v1_set_margin(app.layer_surface, 0, 0, DOCK_MARGIN_BOTTOM, 0);
	zwlr_layer_surface_v1_set_exclusive_zone(app.layer_surface,
		ZYRECA_DOCK_HEIGHT + DOCK_MARGIN_BOTTOM);
	zwlr_layer_surface_v1_set_keyboard_interactivity(app.layer_surface,
		ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
	zwlr_layer_surface_v1_add_listener(app.layer_surface, &layer_surface_listener, &app);
	wl_surface_commit(app.surface);

	while (app.running && !g_stop_signal) {
		if (app.needs_redraw && app.configured) {
			render_dock(&app);
		}
		if (!app.running || g_stop_signal) {
			break;
		}
		while (wl_display_prepare_read(app.display) != 0) {
			if (wl_display_dispatch_pending(app.display) < 0) {
				app.running = false;
				break;
			}
		}
		if (!app.running || g_stop_signal) {
			wl_display_cancel_read(app.display);
			break;
		}
		if (wl_display_flush(app.display) < 0 && errno != EAGAIN) {
			wl_display_cancel_read(app.display);
			break;
		}

		struct pollfd pfd = {
			.fd = wl_display_get_fd(app.display),
			.events = POLLIN,
			.revents = 0,
		};
		int ret = poll(&pfd, 1, -1);
		if (ret > 0 && (pfd.revents & POLLIN)) {
			if (wl_display_read_events(app.display) < 0) {
				break;
			}
			if (wl_display_dispatch_pending(app.display) < 0) {
				break;
			}
		} else {
			wl_display_cancel_read(app.display);
			if (ret < 0 && errno != EINTR) {
				break;
			}
		}
	}

	cleanup_app(&app);
	return 0;
}
