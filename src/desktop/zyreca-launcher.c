#define _GNU_SOURCE
#include <cairo.h>
#include <ctype.h>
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
#include <xkbcommon/xkbcommon.h>

#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "zyreca_theme.h"

#define ZYRECA_BTN_LEFT 0x110u
#define LAUNCHER_W 480
#define LAUNCHER_H 380
#define LAUNCHER_SHM_SLOTS 2
#define LAUNCHER_MAX_ITEMS 16
#define LAUNCHER_VISIBLE_ROWS 6
#define LAUNCHER_SEARCH_MAX 128

enum launcher_mode {
	MODE_APPS = 0,
	MODE_POWER = 1,
};

struct launcher_item {
	const char *title;
	const char *subtitle;
	const char *tag;
	const char *const *argv;
	bool switch_to_power;
};

static const char *const CMD_TERM[] = { "foot", NULL };
static const char *const CMD_HTOP[] = { "foot", "-e", "htop", NULL };
static const char *const CMD_INFO[] = {
	"foot", "-e", "sh", "-c", "zyreca-info; echo \"Press Enter...\"; read _", NULL
};
static const char *const CMD_ZPKG[] = {
	"foot", "-e", "sh", "-c", "zpkg list; echo \"Press Enter...\"; read _", NULL
};
static const char *const CMD_WIFI[] = {
	"foot", "-e", "sh", "-c", "zyreca-wifi; echo \"Press Enter...\"; read _", NULL
};
static const char *const CMD_NET[] = {
	"foot", "-e", "sh", "-c", "zyreca-net; echo \"Press Enter...\"; read _", NULL
};
static const char *const CMD_UPGRADE[] = {
	"foot", "-e", "sh", "-c", "zyreca-upgrade; echo \"Press Enter...\"; read _", NULL
};
static const char *const CMD_BROWSER[] = {
	"sh", "-c",
	"if command -v chromium >/dev/null 2>&1; then exec chromium >/tmp/chromium.log 2>&1; "
	"else exec foot -e sh -c 'echo \"Chromium is not installed yet.\"; echo \"\"; "
	"echo \"Install via GitHub Release URL:\"; "
	"echo \"  zpkg install https://github.com/ranjanlive/ZyrecaOS/releases/latest/download/chromium-136.0.7103.113-x86_64.zpkg\"; "
	"echo \"\"; echo \"Press Enter...\"; read _'; fi",
	NULL
};
static const char *const CMD_PART[] = {
	"foot", "-e", "sh", "-c", "zyreca-part; echo \"Press Enter...\"; read _", NULL
};
static const char *const CMD_SH[] = { "foot", "-e", "sh", NULL };
static const char *const CMD_REBOOT[] = { "reboot", NULL };
static const char *const CMD_POWEROFF[] = { "poweroff", NULL };
static const char *const CMD_EXIT_WM[] = {
	"sh", "-c", "pkill -TERM -x zyreca-wm || killall -TERM zyreca-wm", NULL
};

static const struct launcher_item APP_ITEMS[] = {
	{ "Terminal",          "Wayland terminal emulator (foot)",          "APP",  CMD_TERM,    false },
	{ "Browser",           "Chromium web browser (Wayland)",            "WEB",  CMD_BROWSER, false },
	{ "System Monitor",    "Live CPU, memory & processes (htop)",       "SYS",  CMD_HTOP,    false },
	{ "System Info",       "Kernel, OS release & hardware (zyreca-info)", "SYS", CMD_INFO,   false },
	{ "Package Manager",   "List & manage packages (zpkg)",             "PKG",  CMD_ZPKG,    false },
	{ "Wi-Fi Setup",       "Configure wireless network (zyreca-wifi)",  "NET",  CMD_WIFI,    false },
	{ "Network Tools",     "Interface status & diagnostics (zyreca-net)", "NET", CMD_NET,    false },
	{ "Upgrade OS",        "OTA update check & upgrade (zyreca-upgrade)", "OTA", CMD_UPGRADE, false },
	{ "Disk & Partitions", "Storage & partition utility (zyreca-part)", "DISK", CMD_PART,    false },
	{ "POSIX Shell",       "Interactive /bin/sh session",               "SH",   CMD_SH,      false },
	{ "Power & Session",   "Reboot, power off, or exit desktop",        "PWR",  NULL,        true  },
};
static const int NUM_APP_ITEMS = (int)(sizeof(APP_ITEMS) / sizeof(APP_ITEMS[0]));

static const struct launcher_item POWER_ITEMS[] = {
	{ "Terminal",     "Open Wayland terminal (foot)",              "APP", CMD_TERM,     false },
	{ "System Info",  "View ZyrecaOS system summary",              "SYS", CMD_INFO,     false },
	{ "Wi-Fi Setup",  "Connect or manage wireless network",        "NET", CMD_WIFI,     false },
	{ "Upgrade OS",   "Run ZyrecaOS OTA system upgrade",           "OTA", CMD_UPGRADE,  false },
	{ "Reboot",       "Restart system cleanly via osctl",          "PWR", CMD_REBOOT,   false },
	{ "Power Off",    "Shut down hardware cleanly via osctl",      "PWR", CMD_POWEROFF, false },
	{ "Exit Desktop", "Terminate zyreca-wm compositor session",    "WM",  CMD_EXIT_WM,  false },
};
static const int NUM_POWER_ITEMS = (int)(sizeof(POWER_ITEMS) / sizeof(POWER_ITEMS[0]));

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

struct rect_f {
	double x;
	double y;
	double w;
	double h;
};

struct launcher_app {
	struct wl_display *display;
	struct wl_registry *registry;
	struct wl_compositor *compositor;
	uint32_t compositor_ver;
	struct wl_shm *shm;
	struct zwlr_layer_shell_v1 *layer_shell;
	struct wl_seat *seat;
	struct wl_pointer *pointer;
	struct wl_keyboard *keyboard;
	struct wl_output *output;

	struct wl_surface *surface;
	struct zwlr_layer_surface_v1 *layer_surface;
	struct shm_slot slots[LAUNCHER_SHM_SLOTS];

	struct xkb_context *xkb_ctx;
	struct xkb_keymap *xkb_keymap;
	struct xkb_state *xkb_state;

	int width;
	int height;
	bool configured;
	bool needs_redraw;
	bool running;

	enum launcher_mode mode;
	char search[LAUNCHER_SEARCH_MAX];
	size_t search_len;

	int filtered[LAUNCHER_MAX_ITEMS];
	int num_filtered;
	int selected;
	int scroll_offset;

	double pointer_x;
	double pointer_y;
	bool pointer_inside;
	int hover_row;
	bool hover_close;
	bool hover_mode;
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

static bool ascii_contains_ci(const char *haystack, const char *needle) {
	if (!needle || needle[0] == '\0') {
		return true;
	}
	if (!haystack) {
		return false;
	}
	size_t nlen = strlen(needle);
	for (size_t i = 0; haystack[i] != '\0'; i++) {
		size_t j = 0;
		while (j < nlen && haystack[i + j] != '\0') {
			int ch1 = tolower((unsigned char)haystack[i + j]);
			int ch2 = tolower((unsigned char)needle[j]);
			if (ch1 != ch2) {
				break;
			}
			j++;
		}
		if (j == nlen) {
			return true;
		}
	}
	return false;
}

static const struct launcher_item *active_items(enum launcher_mode mode, int *out_count) {
	if (mode == MODE_POWER) {
		*out_count = NUM_POWER_ITEMS;
		return POWER_ITEMS;
	}
	*out_count = NUM_APP_ITEMS;
	return APP_ITEMS;
}

static void refilter_items(struct launcher_app *app) {
	int total = 0;
	const struct launcher_item *items = active_items(app->mode, &total);
	app->num_filtered = 0;
	for (int i = 0; i < total && app->num_filtered < LAUNCHER_MAX_ITEMS; i++) {
		if (ascii_contains_ci(items[i].title, app->search) ||
		    ascii_contains_ci(items[i].subtitle, app->search) ||
		    ascii_contains_ci(items[i].tag, app->search)) {
			app->filtered[app->num_filtered++] = i;
		}
	}
	if (app->num_filtered == 0) {
		app->selected = 0;
		app->scroll_offset = 0;
	} else {
		if (app->selected >= app->num_filtered) {
			app->selected = app->num_filtered - 1;
		}
		if (app->selected < 0) {
			app->selected = 0;
		}
		if (app->scroll_offset > app->selected) {
			app->scroll_offset = app->selected;
		}
		if (app->selected >= app->scroll_offset + LAUNCHER_VISIBLE_ROWS) {
			app->scroll_offset = app->selected - LAUNCHER_VISIBLE_ROWS + 1;
		}
		if (app->scroll_offset < 0) {
			app->scroll_offset = 0;
		}
	}
}

static void activate_filtered_index(struct launcher_app *app, int fidx) {
	if (fidx < 0 || fidx >= app->num_filtered) {
		return;
	}
	int total = 0;
	const struct launcher_item *items = active_items(app->mode, &total);
	int real_idx = app->filtered[fidx];
	if (real_idx < 0 || real_idx >= total) {
		return;
	}
	const struct launcher_item *it = &items[real_idx];
	if (it->switch_to_power) {
		app->mode = MODE_POWER;
		app->search[0] = '\0';
		app->search_len = 0;
		app->selected = 0;
		app->scroll_offset = 0;
		refilter_items(app);
		app->needs_redraw = true;
		return;
	}
	if (it->argv) {
		spawn_detached(it->argv);
		app->running = false;
	}
}

static void toggle_mode(struct launcher_app *app) {
	app->mode = (app->mode == MODE_APPS) ? MODE_POWER : MODE_APPS;
	app->search[0] = '\0';
	app->search_len = 0;
	app->selected = 0;
	app->scroll_offset = 0;
	refilter_items(app);
	app->needs_redraw = true;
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

static struct shm_slot *acquire_shm_slot(struct launcher_app *app, int width, int height) {
	if (!app->shm || width <= 0 || height <= 0) {
		return NULL;
	}
	struct shm_slot *slot = NULL;
	for (int i = 0; i < LAUNCHER_SHM_SLOTS; i++) {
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
	int fd = memfd_create("zyreca-launcher-shm", MFD_CLOEXEC);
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

static void compute_layout(const struct launcher_app *app,
		struct rect_f *card, struct rect_f *close_btn,
		struct rect_f *mode_btn, struct rect_f *list_area, double *row_h) {
	double cw = (app->width >= LAUNCHER_W) ? (double)LAUNCHER_W : (double)app->width;
	double ch = (app->height >= LAUNCHER_H) ? (double)LAUNCHER_H : (double)app->height;
	card->x = ((double)app->width - cw) * 0.5;
	card->y = ((double)app->height - ch) * 0.5;
	card->w = cw;
	card->h = ch;

	close_btn->w = 24.0;
	close_btn->h = 22.0;
	close_btn->x = card->x + card->w - 14.0 - close_btn->w;
	close_btn->y = card->y + 12.0;

	mode_btn->w = 64.0;
	mode_btn->h = 22.0;
	mode_btn->x = close_btn->x - 8.0 - mode_btn->w;
	mode_btn->y = card->y + 12.0;

	list_area->x = card->x + 14.0;
	list_area->y = card->y + 92.0;
	list_area->w = card->w - 28.0;
	list_area->h = card->h - 122.0;
	*row_h = list_area->h / (double)LAUNCHER_VISIBLE_ROWS;
}

static bool point_in_rect(double px, double py, const struct rect_f *r) {
	return px >= r->x && px <= r->x + r->w && py >= r->y && py <= r->y + r->h;
}

static void update_hover_state(struct launcher_app *app) {
	bool prev_close = app->hover_close;
	bool prev_mode = app->hover_mode;
	int prev_row = app->hover_row;

	app->hover_close = false;
	app->hover_mode = false;
	app->hover_row = -1;

	if (app->pointer_inside) {
		struct rect_f card, close_btn, mode_btn, list_area;
		double row_h = 0.0;
		compute_layout(app, &card, &close_btn, &mode_btn, &list_area, &row_h);
		if (point_in_rect(app->pointer_x, app->pointer_y, &close_btn)) {
			app->hover_close = true;
		} else if (point_in_rect(app->pointer_x, app->pointer_y, &mode_btn)) {
			app->hover_mode = true;
		} else if (point_in_rect(app->pointer_x, app->pointer_y, &list_area) && row_h > 0.0) {
			int vis_idx = (int)((app->pointer_y - list_area.y) / row_h);
			int fidx = app->scroll_offset + vis_idx;
			if (vis_idx >= 0 && vis_idx < LAUNCHER_VISIBLE_ROWS && fidx < app->num_filtered) {
				app->hover_row = fidx;
			}
		}
	}

	if (prev_close != app->hover_close || prev_mode != app->hover_mode || prev_row != app->hover_row) {
		app->needs_redraw = true;
	}
}

static void render_launcher(struct launcher_app *app) {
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

	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.0);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

	struct rect_f card, close_btn, mode_btn, list_area;
	double row_h = 0.0;
	compute_layout(app, &card, &close_btn, &mode_btn, &list_area, &row_h);

	/* Modal surface card */
	rounded_rect_path(cr, card.x + 1.0, card.y + 1.0, card.w - 2.0, card.h - 2.0, 14.0);
	set_source_hex(cr, ZYRECA_SURF_HEX, 0.98);
	cairo_fill_preserve(cr);
	set_source_hex(cr, ZYRECA_ACCENT_HEX, 0.55);
	cairo_set_line_width(cr, 1.5);
	cairo_stroke(cr);

	/* Header title */
	cairo_select_font_face(cr, "DejaVu Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
	cairo_set_font_size(cr, 13.0);
	set_source_hex(cr, ZYRECA_ACCENT_HEX, 1.0);
	cairo_arc(cr, card.x + 20.0, card.y + 23.0, 4.0, 0.0, 6.2831853);
	cairo_fill(cr);

	const char *header_title = (app->mode == MODE_POWER)
		? "Zyreca Power & Session"
		: "Zyreca Launcher";
	set_source_hex(cr, ZYRECA_TEXT_HEX, 1.0);
	cairo_move_to(cr, card.x + 31.0, card.y + 27.5);
	cairo_show_text(cr, header_title);

	/* Mode toggle pill */
	rounded_rect_path(cr, mode_btn.x, mode_btn.y, mode_btn.w, mode_btn.h, 6.0);
	set_source_hex(cr, app->hover_mode ? ZYRECA_ACCENT_HEX : ZYRECA_CARD_HEX,
		app->hover_mode ? 0.22 : 1.0);
	cairo_fill_preserve(cr);
	set_source_hex(cr, app->hover_mode ? ZYRECA_ACCENT_HEX : ZYRECA_BORDER_INACTIVE_HEX, 0.9);
	cairo_set_line_width(cr, 1.0);
	cairo_stroke(cr);

	const char *mode_lbl = (app->mode == MODE_POWER) ? "Apps" : "Power";
	cairo_select_font_face(cr, "DejaVu Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
	cairo_set_font_size(cr, 10.5);
	cairo_text_extents_t ext;
	cairo_text_extents(cr, mode_lbl, &ext);
	set_source_hex(cr, app->hover_mode ? ZYRECA_ACCENT_HEX : ZYRECA_TEXT_HEX, 1.0);
	cairo_move_to(cr,
		mode_btn.x + (mode_btn.w - ext.width) * 0.5 - ext.x_bearing,
		mode_btn.y + (mode_btn.h - ext.height) * 0.5 - ext.y_bearing);
	cairo_show_text(cr, mode_lbl);

	/* Close [X] button */
	rounded_rect_path(cr, close_btn.x, close_btn.y, close_btn.w, close_btn.h, 6.0);
	set_source_hex(cr, app->hover_close ? ZYRECA_ACCENT_HEX : ZYRECA_CARD_HEX,
		app->hover_close ? 0.25 : 1.0);
	cairo_fill_preserve(cr);
	set_source_hex(cr, app->hover_close ? ZYRECA_ACCENT_HEX : ZYRECA_BORDER_INACTIVE_HEX, 0.9);
	cairo_set_line_width(cr, 1.0);
	cairo_stroke(cr);

	set_source_hex(cr, app->hover_close ? ZYRECA_ACCENT_HEX : ZYRECA_TEXT_HEX, 0.95);
	cairo_set_line_width(cr, 1.6);
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
	double cx = close_btn.x + close_btn.w * 0.5;
	double cy = close_btn.y + close_btn.h * 0.5;
	cairo_move_to(cr, cx - 4.0, cy - 4.0);
	cairo_line_to(cr, cx + 4.0, cy + 4.0);
	cairo_move_to(cr, cx + 4.0, cy - 4.0);
	cairo_line_to(cr, cx - 4.0, cy + 4.0);
	cairo_stroke(cr);

	/* Search input box */
	double sx = card.x + 14.0;
	double sy = card.y + 44.0;
	double sw = card.w - 28.0;
	double sh = 36.0;
	rounded_rect_path(cr, sx, sy, sw, sh, 8.0);
	set_source_hex(cr, ZYRECA_CARD_HEX, 1.0);
	cairo_fill_preserve(cr);
	set_source_hex(cr, ZYRECA_ACCENT_HEX, 0.45);
	cairo_set_line_width(cr, 1.1);
	cairo_stroke(cr);

	cairo_select_font_face(cr, "DejaVu Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
	cairo_set_font_size(cr, 12.0);
	set_source_hex(cr, ZYRECA_ACCENT_HEX, 1.0);
	cairo_move_to(cr, sx + 12.0, sy + 22.0);
	cairo_show_text(cr, ">");

	cairo_select_font_face(cr, "DejaVu Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
	cairo_set_font_size(cr, 12.5);
	if (app->search_len > 0) {
		set_source_hex(cr, ZYRECA_TEXT_HEX, 1.0);
		cairo_move_to(cr, sx + 28.0, sy + 22.5);
		cairo_show_text(cr, app->search);
		cairo_text_extents(cr, app->search, &ext);
		set_source_hex(cr, ZYRECA_ACCENT_HEX, 0.9);
		cairo_rectangle(cr, sx + 30.0 + ext.x_advance, sy + 9.0, 2.0, 18.0);
		cairo_fill(cr);
	} else {
		const char *ph = (app->mode == MODE_POWER)
			? "Filter power & session actions..."
			: "Type to search apps & Zyreca tools...";
		set_source_hex(cr, ZYRECA_MUTED_HEX, 0.9);
		cairo_move_to(cr, sx + 28.0, sy + 22.5);
		cairo_show_text(cr, ph);
	}

	/* Items list */
	int total = 0;
	const struct launcher_item *items = active_items(app->mode, &total);

	if (app->num_filtered == 0) {
		cairo_select_font_face(cr, "DejaVu Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
		cairo_set_font_size(cr, 12.0);
		set_source_hex(cr, ZYRECA_MUTED_HEX, 1.0);
		const char *empty_msg = "No matching entries";
		cairo_text_extents(cr, empty_msg, &ext);
		cairo_move_to(cr, list_area.x + (list_area.w - ext.width) * 0.5,
			list_area.y + list_area.h * 0.45);
		cairo_show_text(cr, empty_msg);
	} else {
		for (int v = 0; v < LAUNCHER_VISIBLE_ROWS; v++) {
			int fidx = app->scroll_offset + v;
			if (fidx >= app->num_filtered) {
				break;
			}
			int real_idx = app->filtered[fidx];
			if (real_idx < 0 || real_idx >= total) {
				continue;
			}
			const struct launcher_item *it = &items[real_idx];
			double ry = list_area.y + (double)v * row_h + 2.0;
			double rh = row_h - 4.0;
			bool sel = (fidx == app->selected);
			bool hov = (fidx == app->hover_row);

			if (sel || hov) {
				rounded_rect_path(cr, list_area.x, ry, list_area.w, rh, 8.0);
				set_source_hex(cr, ZYRECA_CARD_HEX, sel ? 1.0 : 0.7);
				cairo_fill_preserve(cr);
				set_source_hex(cr, ZYRECA_ACCENT_HEX, sel ? 0.85 : 0.35);
				cairo_set_line_width(cr, sel ? 1.2 : 1.0);
				cairo_stroke(cr);
			}

			/* Tag badge */
			double tag_w = 42.0;
			double tag_h = 20.0;
			double tag_x = list_area.x + 10.0;
			double tag_y = ry + (rh - tag_h) * 0.5;
			rounded_rect_path(cr, tag_x, tag_y, tag_w, tag_h, 5.0);
			set_source_hex(cr, sel ? ZYRECA_ACCENT_HEX : ZYRECA_BORDER_INACTIVE_HEX,
				sel ? 0.22 : 0.85);
			cairo_fill(cr);

			cairo_select_font_face(cr, "DejaVu Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
			cairo_set_font_size(cr, 9.5);
			cairo_text_extents(cr, it->tag, &ext);
			set_source_hex(cr, sel ? ZYRECA_ACCENT_HEX : ZYRECA_MUTED_HEX, 1.0);
			cairo_move_to(cr,
				tag_x + (tag_w - ext.width) * 0.5 - ext.x_bearing,
				tag_y + (tag_h - ext.height) * 0.5 - ext.y_bearing);
			cairo_show_text(cr, it->tag);

			/* Title + Subtitle */
			cairo_select_font_face(cr, "DejaVu Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
			cairo_set_font_size(cr, 12.0);
			set_source_hex(cr, sel ? ZYRECA_ACCENT_HEX : ZYRECA_TEXT_HEX, 1.0);
			cairo_move_to(cr, tag_x + tag_w + 12.0, ry + 16.5);
			cairo_show_text(cr, it->title);

			cairo_select_font_face(cr, "DejaVu Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
			cairo_set_font_size(cr, 10.0);
			set_source_hex(cr, ZYRECA_MUTED_HEX, 0.95);
			cairo_move_to(cr, tag_x + tag_w + 12.0, ry + 31.0);
			cairo_show_text(cr, it->subtitle);
		}
	}

	/* Footer hint bar */
	cairo_select_font_face(cr, "DejaVu Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
	cairo_set_font_size(cr, 9.5);
	set_source_hex(cr, ZYRECA_MUTED_HEX, 0.9);
	cairo_move_to(cr, card.x + 16.0, card.y + card.h - 11.0);
	cairo_show_text(cr, "Up/Down: Select   Enter: Launch   Tab: Mode   Esc: Close");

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
	struct launcher_app *app = data;
	zwlr_layer_surface_v1_ack_configure(ls, serial);
	app->width = (width > 0) ? (int)width : LAUNCHER_W;
	app->height = (height > 0) ? (int)height : LAUNCHER_H;
	app->configured = true;
	app->needs_redraw = true;
}

static void layer_surface_closed(void *data, struct zwlr_layer_surface_v1 *ls) {
	(void)ls;
	struct launcher_app *app = data;
	app->running = false;
}

static const struct zwlr_layer_surface_v1_listener layer_surface_listener = {
	.configure = layer_surface_configure,
	.closed = layer_surface_closed,
};

static void pointer_enter(void *data, struct wl_pointer *pointer, uint32_t serial,
		struct wl_surface *surface, wl_fixed_t sx, wl_fixed_t sy) {
	(void)pointer; (void)serial; (void)surface;
	struct launcher_app *app = data;
	app->pointer_inside = true;
	app->pointer_x = wl_fixed_to_double(sx);
	app->pointer_y = wl_fixed_to_double(sy);
	update_hover_state(app);
}

static void pointer_leave(void *data, struct wl_pointer *pointer, uint32_t serial,
		struct wl_surface *surface) {
	(void)pointer; (void)serial; (void)surface;
	struct launcher_app *app = data;
	app->pointer_inside = false;
	update_hover_state(app);
}

static void pointer_motion(void *data, struct wl_pointer *pointer, uint32_t time,
		wl_fixed_t sx, wl_fixed_t sy) {
	(void)pointer; (void)time;
	struct launcher_app *app = data;
	app->pointer_x = wl_fixed_to_double(sx);
	app->pointer_y = wl_fixed_to_double(sy);
	update_hover_state(app);
}

static void pointer_button(void *data, struct wl_pointer *pointer, uint32_t serial,
		uint32_t time, uint32_t button, uint32_t state) {
	(void)pointer; (void)serial; (void)time;
	struct launcher_app *app = data;
	if (state != WL_POINTER_BUTTON_STATE_PRESSED || button != ZYRECA_BTN_LEFT) {
		return;
	}
	struct rect_f card, close_btn, mode_btn, list_area;
	double row_h = 0.0;
	compute_layout(app, &card, &close_btn, &mode_btn, &list_area, &row_h);

	/* Clicking outside card or on close button exits cleanly */
	if (!point_in_rect(app->pointer_x, app->pointer_y, &card) ||
	    point_in_rect(app->pointer_x, app->pointer_y, &close_btn)) {
		app->running = false;
		return;
	}
	if (point_in_rect(app->pointer_x, app->pointer_y, &mode_btn)) {
		toggle_mode(app);
		return;
	}
	if (point_in_rect(app->pointer_x, app->pointer_y, &list_area) && row_h > 0.0) {
		int vis_idx = (int)((app->pointer_y - list_area.y) / row_h);
		int fidx = app->scroll_offset + vis_idx;
		if (vis_idx >= 0 && vis_idx < LAUNCHER_VISIBLE_ROWS && fidx < app->num_filtered) {
			app->selected = fidx;
			activate_filtered_index(app, fidx);
		}
	}
}

static void pointer_axis(void *data, struct wl_pointer *pointer, uint32_t time,
		uint32_t axis, wl_fixed_t value) {
	(void)pointer; (void)time;
	struct launcher_app *app = data;
	if (axis != WL_POINTER_AXIS_VERTICAL_SCROLL || app->num_filtered <= 0) {
		return;
	}
	double v = wl_fixed_to_double(value);
	if (v > 0.0 && app->selected + 1 < app->num_filtered) {
		app->selected++;
	} else if (v < 0.0 && app->selected > 0) {
		app->selected--;
	}
	if (app->selected < app->scroll_offset) {
		app->scroll_offset = app->selected;
	} else if (app->selected >= app->scroll_offset + LAUNCHER_VISIBLE_ROWS) {
		app->scroll_offset = app->selected - LAUNCHER_VISIBLE_ROWS + 1;
	}
	app->needs_redraw = true;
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

static void keyboard_keymap(void *data, struct wl_keyboard *kb, uint32_t format,
		int32_t fd, uint32_t size) {
	(void)kb;
	struct launcher_app *app = data;
	if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 || size == 0) {
		close(fd);
		return;
	}
	char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
	if (map == MAP_FAILED) {
		close(fd);
		return;
	}
	struct xkb_keymap *km = xkb_keymap_new_from_string(
		app->xkb_ctx, map, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
	munmap(map, size);
	close(fd);
	if (!km) {
		return;
	}
	struct xkb_state *st = xkb_state_new(km);
	if (!st) {
		xkb_keymap_unref(km);
		return;
	}
	if (app->xkb_state) xkb_state_unref(app->xkb_state);
	if (app->xkb_keymap) xkb_keymap_unref(app->xkb_keymap);
	app->xkb_keymap = km;
	app->xkb_state = st;
}

static void keyboard_enter(void *data, struct wl_keyboard *kb, uint32_t serial,
		struct wl_surface *surface, struct wl_array *keys) {
	(void)data; (void)kb; (void)serial; (void)surface; (void)keys;
}

static void keyboard_leave(void *data, struct wl_keyboard *kb, uint32_t serial,
		struct wl_surface *surface) {
	(void)data; (void)kb; (void)serial; (void)surface;
}

static void keyboard_key(void *data, struct wl_keyboard *kb, uint32_t serial,
		uint32_t time, uint32_t key, uint32_t state) {
	(void)kb; (void)serial; (void)time;
	struct launcher_app *app = data;
	if (state != WL_KEYBOARD_KEY_STATE_PRESSED || !app->xkb_state) {
		return;
	}

	xkb_keycode_t keycode = key + 8;
	xkb_keysym_t sym = xkb_state_key_get_one_sym(app->xkb_state, keycode);
	bool ctrl = xkb_state_mod_name_is_active(
		app->xkb_state, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0;
	bool alt = xkb_state_mod_name_is_active(
		app->xkb_state, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0;

	if (sym == XKB_KEY_Escape) {
		app->running = false;
		return;
	}
	if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
		activate_filtered_index(app, app->selected);
		return;
	}
	if (sym == XKB_KEY_Tab || sym == XKB_KEY_ISO_Left_Tab) {
		toggle_mode(app);
		return;
	}
	if (sym == XKB_KEY_Up || sym == XKB_KEY_KP_Up || (ctrl && (sym == XKB_KEY_p || sym == XKB_KEY_P))) {
		if (app->num_filtered > 0) {
			app->selected = (app->selected > 0) ? (app->selected - 1) : (app->num_filtered - 1);
			if (app->selected < app->scroll_offset) {
				app->scroll_offset = app->selected;
			} else if (app->selected >= app->scroll_offset + LAUNCHER_VISIBLE_ROWS) {
				app->scroll_offset = app->selected - LAUNCHER_VISIBLE_ROWS + 1;
			}
			app->needs_redraw = true;
		}
		return;
	}
	if (sym == XKB_KEY_Down || sym == XKB_KEY_KP_Down || (ctrl && (sym == XKB_KEY_n || sym == XKB_KEY_N))) {
		if (app->num_filtered > 0) {
			app->selected = (app->selected + 1 < app->num_filtered) ? (app->selected + 1) : 0;
			if (app->selected < app->scroll_offset) {
				app->scroll_offset = app->selected;
			} else if (app->selected >= app->scroll_offset + LAUNCHER_VISIBLE_ROWS) {
				app->scroll_offset = app->selected - LAUNCHER_VISIBLE_ROWS + 1;
			}
			app->needs_redraw = true;
		}
		return;
	}
	if (sym == XKB_KEY_BackSpace) {
		if (ctrl) {
			app->search_len = 0;
			app->search[0] = '\0';
		} else if (app->search_len > 0) {
			while (app->search_len > 0 && ((unsigned char)app->search[app->search_len - 1] & 0xC0u) == 0x80u) {
				app->search_len--;
			}
			if (app->search_len > 0) {
				app->search_len--;
			}
			app->search[app->search_len] = '\0';
		}
		app->selected = 0;
		app->scroll_offset = 0;
		refilter_items(app);
		app->needs_redraw = true;
		return;
	}
	if (ctrl && (sym == XKB_KEY_u || sym == XKB_KEY_U)) {
		app->search_len = 0;
		app->search[0] = '\0';
		app->selected = 0;
		app->scroll_offset = 0;
		refilter_items(app);
		app->needs_redraw = true;
		return;
	}

	if (!ctrl && !alt) {
		char utf8[16];
		int len = xkb_state_key_get_utf8(app->xkb_state, keycode, utf8, sizeof(utf8));
		if (len > 0 && (unsigned char)utf8[0] >= 0x20u && (unsigned char)utf8[0] != 0x7Fu) {
			if (app->search_len + (size_t)len < LAUNCHER_SEARCH_MAX) {
				memcpy(app->search + app->search_len, utf8, (size_t)len);
				app->search_len += (size_t)len;
				app->search[app->search_len] = '\0';
				app->selected = 0;
				app->scroll_offset = 0;
				refilter_items(app);
				app->needs_redraw = true;
			}
		}
	}
}

static void keyboard_modifiers(void *data, struct wl_keyboard *kb, uint32_t serial,
		uint32_t mods_depressed, uint32_t mods_latched, uint32_t mods_locked, uint32_t group) {
	(void)kb; (void)serial;
	struct launcher_app *app = data;
	if (app->xkb_state) {
		xkb_state_update_mask(app->xkb_state,
			mods_depressed, mods_latched, mods_locked, 0, 0, group);
	}
}

static void keyboard_repeat_info(void *data, struct wl_keyboard *kb, int32_t rate, int32_t delay) {
	(void)data; (void)kb; (void)rate; (void)delay;
}

static const struct wl_keyboard_listener keyboard_listener = {
	.keymap = keyboard_keymap,
	.enter = keyboard_enter,
	.leave = keyboard_leave,
	.key = keyboard_key,
	.modifiers = keyboard_modifiers,
	.repeat_info = keyboard_repeat_info,
};

static void seat_capabilities(void *data, struct wl_seat *seat, uint32_t caps) {
	struct launcher_app *app = data;
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !app->pointer) {
		app->pointer = wl_seat_get_pointer(seat);
		if (app->pointer) {
			wl_pointer_add_listener(app->pointer, &pointer_listener, app);
		}
	} else if (!(caps & WL_SEAT_CAPABILITY_POINTER) && app->pointer) {
		wl_pointer_destroy(app->pointer);
		app->pointer = NULL;
	}

	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !app->keyboard) {
		app->keyboard = wl_seat_get_keyboard(seat);
		if (app->keyboard) {
			wl_keyboard_add_listener(app->keyboard, &keyboard_listener, app);
		}
	} else if (!(caps & WL_SEAT_CAPABILITY_KEYBOARD) && app->keyboard) {
		wl_keyboard_destroy(app->keyboard);
		app->keyboard = NULL;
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
	struct launcher_app *app = data;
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

static void cleanup_app(struct launcher_app *app) {
	for (int i = 0; i < LAUNCHER_SHM_SLOTS; i++) {
		destroy_shm_slot(&app->slots[i]);
	}
	if (app->layer_surface) zwlr_layer_surface_v1_destroy(app->layer_surface);
	if (app->surface) wl_surface_destroy(app->surface);
	if (app->keyboard) wl_keyboard_destroy(app->keyboard);
	if (app->pointer) wl_pointer_destroy(app->pointer);
	if (app->seat) wl_seat_destroy(app->seat);
	if (app->output) wl_output_destroy(app->output);
	if (app->layer_shell) zwlr_layer_shell_v1_destroy(app->layer_shell);
	if (app->shm) wl_shm_destroy(app->shm);
	if (app->compositor) wl_compositor_destroy(app->compositor);
	if (app->registry) wl_registry_destroy(app->registry);
	if (app->display) wl_display_disconnect(app->display);
	if (app->xkb_state) xkb_state_unref(app->xkb_state);
	if (app->xkb_keymap) xkb_keymap_unref(app->xkb_keymap);
	if (app->xkb_ctx) xkb_context_unref(app->xkb_ctx);
}

int main(int argc, char **argv) {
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

	struct launcher_app app;
	memset(&app, 0, sizeof(app));
	for (int i = 0; i < LAUNCHER_SHM_SLOTS; i++) {
		app.slots[i].fd = -1;
	}
	app.hover_row = -1;
	app.running = true;
	app.mode = MODE_APPS;
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--power") == 0 || strcmp(argv[i], "-p") == 0) {
			app.mode = MODE_POWER;
		}
	}
	refilter_items(&app);

	app.xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	if (!app.xkb_ctx) {
		fprintf(stderr, "zyreca-launcher: failed to create xkb context\n");
		return 1;
	}

	app.display = wl_display_connect(NULL);
	if (!app.display) {
		fprintf(stderr, "zyreca-launcher: failed to connect to Wayland display\n");
		cleanup_app(&app);
		return 1;
	}
	app.registry = wl_display_get_registry(app.display);
	wl_registry_add_listener(app.registry, &registry_listener, &app);
	wl_display_roundtrip(app.display);
	wl_display_roundtrip(app.display);

	if (!app.compositor || !app.shm || !app.layer_shell) {
		fprintf(stderr, "zyreca-launcher: missing required Wayland globals (compositor/shm/layer_shell)\n");
		cleanup_app(&app);
		return 1;
	}

	app.surface = wl_compositor_create_surface(app.compositor);
	app.layer_surface = zwlr_layer_shell_v1_get_layer_surface(
		app.layer_shell, app.surface, NULL,
		ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "zyreca-launcher");
	if (!app.surface || !app.layer_surface) {
		fprintf(stderr, "zyreca-launcher: failed to create layer surface\n");
		cleanup_app(&app);
		return 1;
	}

	zwlr_layer_surface_v1_set_size(app.layer_surface, LAUNCHER_W, LAUNCHER_H);
	zwlr_layer_surface_v1_set_anchor(app.layer_surface, 0);
	zwlr_layer_surface_v1_set_exclusive_zone(app.layer_surface, -1);
	zwlr_layer_surface_v1_set_keyboard_interactivity(app.layer_surface,
		ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE);
	zwlr_layer_surface_v1_add_listener(app.layer_surface, &layer_surface_listener, &app);
	wl_surface_commit(app.surface);

	while (app.running && !g_stop_signal) {
		if (app.needs_redraw && app.configured) {
			render_launcher(&app);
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
