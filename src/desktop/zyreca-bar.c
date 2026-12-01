#define _GNU_SOURCE
#include <cairo.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "zyreca_theme.h"

#define ZYRECA_BTN_LEFT 0x110u
#define BAR_SHM_SLOTS 2
#define BAR_MAX_BUTTONS 8

enum bar_action {
	BAR_ACT_NONE = 0,
	BAR_ACT_LAUNCHER,
	BAR_ACT_TERMINAL,
	BAR_ACT_POWER,
};

struct bar_button {
	double x;
	double y;
	double w;
	double h;
	enum bar_action action;
	char label[32];
	bool is_brand;
	bool is_accent;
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

struct sys_telemetry {
	uint64_t prev_cpu_total;
	uint64_t prev_cpu_active;
	bool has_prev_cpu;
	int cpu_pct;
	int ram_pct;
	double ram_used_gb;
	double ram_total_gb;
	bool net_up;
	bool net_wifi;
	char net_iface[32];
	bool has_bat;
	int bat_pct;
	bool bat_charging;
	char clock_str[32];
};

struct bar_app {
	struct wl_display *display;
	struct wl_registry *registry;
	struct wl_compositor *compositor;
	uint32_t compositor_ver;
	struct wl_shm *shm;
	struct zwlr_layer_shell_v1 *layer_shell;
	struct wl_seat *seat;
	uint32_t seat_ver;
	struct wl_pointer *pointer;
	struct wl_output *output;

	struct wl_surface *surface;
	struct zwlr_layer_surface_v1 *layer_surface;
	struct shm_slot slots[BAR_SHM_SLOTS];

	int width;
	int height;
	bool configured;
	bool needs_redraw;
	bool running;

	double pointer_x;
	double pointer_y;
	bool pointer_inside;
	int hover_idx;

	struct bar_button buttons[BAR_MAX_BUTTONS];
	int num_buttons;

	struct sys_telemetry stats;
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

static void run_action(enum bar_action act) {
	switch (act) {
	case BAR_ACT_LAUNCHER: {
		const char *const cmd[] = { "zyreca-launcher", NULL };
		spawn_detached(cmd);
		break;
	}
	case BAR_ACT_TERMINAL: {
		const char *const cmd[] = { "foot", NULL };
		spawn_detached(cmd);
		break;
	}
	case BAR_ACT_POWER: {
		const char *const cmd[] = { "zyreca-launcher", "--power", NULL };
		spawn_detached(cmd);
		break;
	}
	case BAR_ACT_NONE:
	default:
		break;
	}
}

static uint64_t monotonic_ms(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
		return 0;
	}
	return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
}

static bool read_small_file(const char *path, char *buf, size_t cap) {
	FILE *f = fopen(path, "r");
	if (!f) {
		return false;
	}
	size_t n = fread(buf, 1, cap - 1, f);
	fclose(f);
	buf[n] = '\0';
	while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r' || buf[n - 1] == ' ')) {
		buf[--n] = '\0';
	}
	return n > 0;
}

static void update_telemetry(struct sys_telemetry *st) {
	/* CPU from /proc/stat */
	FILE *f = fopen("/proc/stat", "r");
	if (f) {
		char line[256];
		if (fgets(line, sizeof(line), f)) {
			unsigned long long u = 0, n = 0, s = 0, id = 0, iow = 0, irq = 0, sirq = 0, stl = 0;
			int cnt = sscanf(line, "cpu %llu %llu %llu %llu %llu %llu %llu %llu",
				&u, &n, &s, &id, &iow, &irq, &sirq, &stl);
			if (cnt >= 4) {
				uint64_t active = (uint64_t)(u + n + s + irq + sirq + stl);
				uint64_t total = active + (uint64_t)(id + iow);
				if (st->has_prev_cpu && total > st->prev_cpu_total) {
					uint64_t dt = total - st->prev_cpu_total;
					uint64_t da = (active >= st->prev_cpu_active) ? (active - st->prev_cpu_active) : 0;
					int pct = (int)(((da * 100ULL) + (dt / 2ULL)) / dt);
					if (pct < 0) pct = 0;
					if (pct > 100) pct = 100;
					st->cpu_pct = pct;
				}
				st->prev_cpu_total = total;
				st->prev_cpu_active = active;
				st->has_prev_cpu = true;
			}
		}
		fclose(f);
	}

	/* RAM from /proc/meminfo */
	f = fopen("/proc/meminfo", "r");
	if (f) {
		char line[256];
		uint64_t mem_total = 0, mem_avail = 0, mem_free = 0, buffers = 0, cached = 0;
		bool got_avail = false;
		while (fgets(line, sizeof(line), f)) {
			unsigned long long val = 0;
			if (sscanf(line, "MemTotal: %llu kB", &val) == 1) {
				mem_total = (uint64_t)val;
			} else if (sscanf(line, "MemAvailable: %llu kB", &val) == 1) {
				mem_avail = (uint64_t)val;
				got_avail = true;
			} else if (sscanf(line, "MemFree: %llu kB", &val) == 1) {
				mem_free = (uint64_t)val;
			} else if (sscanf(line, "Buffers: %llu kB", &val) == 1) {
				buffers = (uint64_t)val;
			} else if (sscanf(line, "Cached: %llu kB", &val) == 1) {
				cached = (uint64_t)val;
			}
		}
		fclose(f);
		if (!got_avail) {
			mem_avail = mem_free + buffers + cached;
		}
		if (mem_total > 0) {
			uint64_t used = (mem_total >= mem_avail) ? (mem_total - mem_avail) : 0;
			int pct = (int)(((used * 100ULL) + (mem_total / 2ULL)) / mem_total);
			if (pct < 0) pct = 0;
			if (pct > 100) pct = 100;
			st->ram_pct = pct;
			st->ram_used_gb = (double)used / (1024.0 * 1024.0);
			st->ram_total_gb = (double)mem_total / (1024.0 * 1024.0);
		}
	}

	/* Network from /sys/class/net */
	st->net_up = false;
	st->net_wifi = false;
	st->net_iface[0] = '\0';
	DIR *nd = opendir("/sys/class/net");
	if (nd) {
		struct dirent *de;
		while ((de = readdir(nd)) != NULL) {
			if (de->d_name[0] == '.' || strcmp(de->d_name, "lo") == 0) {
				continue;
			}
			char path[320];
			char state[64];
			snprintf(path, sizeof(path), "/sys/class/net/%.64s/operstate", de->d_name);
			if (read_small_file(path, state, sizeof(state)) && strcmp(state, "up") == 0) {
				snprintf(path, sizeof(path), "/sys/class/net/%.64s/wireless", de->d_name);
				struct stat sb;
				bool is_wifi = (stat(path, &sb) == 0 && S_ISDIR(sb.st_mode)) ||
					(strncmp(de->d_name, "wl", 2) == 0);
				if (!st->net_up || is_wifi) {
					st->net_up = true;
					st->net_wifi = is_wifi;
					snprintf(st->net_iface, sizeof(st->net_iface), "%.31s", de->d_name);
					if (is_wifi) {
						break;
					}
				}
			}
		}
		closedir(nd);
	}

	/* Battery from /sys/class/power_supply/BAT* */
	st->has_bat = false;
	st->bat_pct = 0;
	st->bat_charging = false;
	DIR *pd = opendir("/sys/class/power_supply");
	if (pd) {
		struct dirent *de;
		while ((de = readdir(pd)) != NULL) {
			if (strncmp(de->d_name, "BAT", 3) != 0) {
				continue;
			}
			char path[320];
			char val[64];
			snprintf(path, sizeof(path), "/sys/class/power_supply/%.64s/capacity", de->d_name);
			if (read_small_file(path, val, sizeof(val))) {
				int pct = atoi(val);
				if (pct < 0) pct = 0;
				if (pct > 100) pct = 100;
				st->has_bat = true;
				st->bat_pct = pct;
				snprintf(path, sizeof(path), "/sys/class/power_supply/%.64s/status", de->d_name);
				if (read_small_file(path, val, sizeof(val))) {
					st->bat_charging = (strcmp(val, "Charging") == 0);
				}
				break;
			}
		}
		closedir(pd);
	}

	/* Local time */
	time_t now = time(NULL);
	struct tm tm_now;
	if (localtime_r(&now, &tm_now)) {
		strftime(st->clock_str, sizeof(st->clock_str), "%a %H:%M", &tm_now);
	} else {
		snprintf(st->clock_str, sizeof(st->clock_str), "--:--");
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

static struct shm_slot *acquire_shm_slot(struct bar_app *app, int width, int height) {
	if (!app->shm || width <= 0 || height <= 0) {
		return NULL;
	}
	struct shm_slot *slot = NULL;
	for (int i = 0; i < BAR_SHM_SLOTS; i++) {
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

	/* Never leak FDs or wl_buffers on resize */
	destroy_shm_slot(slot);

	int stride = cairo_format_stride_for_width(CAIRO_FORMAT_ARGB32, width);
	if (stride <= 0) {
		return NULL;
	}
	size_t size = (size_t)stride * (size_t)height;
	int fd = memfd_create("zyreca-bar-shm", MFD_CLOEXEC);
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

static int find_hover_button(const struct bar_app *app, double px, double py) {
	if (!app->pointer_inside) {
		return -1;
	}
	for (int i = 0; i < app->num_buttons; i++) {
		const struct bar_button *b = &app->buttons[i];
		if (px >= b->x && px <= b->x + b->w && py >= b->y && py <= b->y + b->h) {
			return i;
		}
	}
	return -1;
}

static void draw_pill_text(cairo_t *cr, double x, double y, double w, double h,
		const char *text, bool bold, double font_size, uint32_t text_hex) {
	cairo_select_font_face(cr, "DejaVu Sans",
		CAIRO_FONT_SLANT_NORMAL,
		bold ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
	cairo_set_font_size(cr, font_size);
	cairo_text_extents_t ext;
	cairo_text_extents(cr, text, &ext);
	double tx = x + (w - ext.width) * 0.5 - ext.x_bearing;
	double ty = y + (h - ext.height) * 0.5 - ext.y_bearing;
	set_source_hex(cr, text_hex, 1.0);
	cairo_move_to(cr, tx, ty);
	cairo_show_text(cr, text);
}

static void render_bar(struct bar_app *app) {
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

	/* Background bar */
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_rgba(cr, ZYRECA_BG_R, ZYRECA_BG_G, ZYRECA_BG_B, 0.96);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

	/* Subtle bottom hairline */
	set_source_hex(cr, ZYRECA_BORDER_INACTIVE_HEX, 0.9);
	cairo_rectangle(cr, 0.0, h - 1.0, w, 1.0);
	cairo_fill(cr);

	const double pad_x = 10.0;
	const double pill_h = h - 10.0;
	const double pill_y = 5.0;
	const double gap = 6.0;
	const double radius = 7.0;

	app->num_buttons = 0;

	/* Left brand pill: ZyrecaOS */
	cairo_select_font_face(cr, "DejaVu Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
	cairo_set_font_size(cr, 11.5);
	cairo_text_extents_t ext;
	cairo_text_extents(cr, "ZyrecaOS", &ext);
	double brand_w = 18.0 + ext.width + 20.0;
	struct bar_button *brand = &app->buttons[app->num_buttons++];
	brand->x = pad_x;
	brand->y = pill_y;
	brand->w = brand_w;
	brand->h = pill_h;
	brand->action = BAR_ACT_LAUNCHER;
	snprintf(brand->label, sizeof(brand->label), "ZyrecaOS");
	brand->is_brand = true;
	brand->is_accent = true;

	/* Right action pills (laid out right-to-left) */
	const struct {
		const char *label;
		enum bar_action act;
		bool accent;
	} right_defs[3] = {
		{ "Power", BAR_ACT_POWER, true },
		{ "Term",  BAR_ACT_TERMINAL, false },
		{ "Apps",  BAR_ACT_LAUNCHER, false },
	};

	double rx = w - pad_x;
	for (int i = 0; i < 3; i++) {
		cairo_select_font_face(cr, "DejaVu Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
		cairo_set_font_size(cr, 11.0);
		cairo_text_extents(cr, right_defs[i].label, &ext);
		double bw = ext.width + 20.0;
		rx -= bw;
		if (app->num_buttons < BAR_MAX_BUTTONS) {
			struct bar_button *b = &app->buttons[app->num_buttons++];
			b->x = rx;
			b->y = pill_y;
			b->w = bw;
			b->h = pill_h;
			b->action = right_defs[i].act;
			snprintf(b->label, sizeof(b->label), "%s", right_defs[i].label);
			b->is_brand = false;
			b->is_accent = right_defs[i].accent;
		}
		rx -= gap;
	}

	double right_limit = rx;
	double left_limit = brand->x + brand->w + 12.0;

	/* Re-evaluate hover index with fresh button coordinates */
	app->hover_idx = find_hover_button(app, app->pointer_x, app->pointer_y);

	/* Draw interactive pills */
	for (int i = 0; i < app->num_buttons; i++) {
		const struct bar_button *b = &app->buttons[i];
		bool hovered = (i == app->hover_idx);
		rounded_rect_path(cr, b->x, b->y, b->w, b->h, radius);
		if (hovered) {
			set_source_hex(cr, b->is_accent ? ZYRECA_ACCENT_HEX : ZYRECA_CARD_HEX,
				b->is_accent ? 0.22 : 1.0);
		} else {
			set_source_hex(cr, b->is_brand ? ZYRECA_CARD_HEX : ZYRECA_SURF_HEX, 1.0);
		}
		cairo_fill_preserve(cr);
		set_source_hex(cr,
			(hovered || b->is_brand) ? ZYRECA_ACCENT_HEX : ZYRECA_BORDER_INACTIVE_HEX,
			hovered ? 0.95 : (b->is_brand ? 0.45 : 0.9));
		cairo_set_line_width(cr, 1.0);
		cairo_stroke(cr);

		if (b->is_brand) {
			/* Neon lime diamond/dot badge */
			double cx = b->x + 12.0;
			double cy = b->y + b->h * 0.5;
			set_source_hex(cr, ZYRECA_ACCENT_HEX, 1.0);
			cairo_arc(cr, cx, cy, 4.0, 0.0, 6.2831853);
			cairo_fill(cr);

			cairo_select_font_face(cr, "DejaVu Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
			cairo_set_font_size(cr, 11.5);
			cairo_text_extents(cr, b->label, &ext);
			set_source_hex(cr, hovered ? ZYRECA_ACCENT_HEX : ZYRECA_TEXT_HEX, 1.0);
			cairo_move_to(cr, b->x + 21.0, b->y + (b->h - ext.height) * 0.5 - ext.y_bearing);
			cairo_show_text(cr, b->label);
		} else {
			uint32_t tc = hovered ? (b->is_accent ? ZYRECA_ACCENT_HEX : ZYRECA_TEXT_HEX) : ZYRECA_TEXT_HEX;
			draw_pill_text(cr, b->x, b->y, b->w, b->h, b->label, true, 11.0, tc);
		}
	}

	/* Telemetry pills between left brand and right action pills */
	char cpu_ram[64];
	snprintf(cpu_ram, sizeof(cpu_ram), "CPU %d%%  RAM %d%% (%.1fG)",
		app->stats.cpu_pct, app->stats.ram_pct, app->stats.ram_used_gb);

	char net_txt[64];
	if (app->stats.net_up) {
		snprintf(net_txt, sizeof(net_txt), "%s %s",
			app->stats.net_wifi ? "WIFI" : "NET", app->stats.net_iface);
	} else {
		snprintf(net_txt, sizeof(net_txt), "NET offline");
	}

	char bat_txt[32];
	if (app->stats.has_bat) {
		snprintf(bat_txt, sizeof(bat_txt), "BAT %d%%%s",
			app->stats.bat_pct, app->stats.bat_charging ? "+" : "");
	} else {
		bat_txt[0] = '\0';
	}

	struct {
		const char *txt;
		bool show_dot;
		bool dot_active;
		bool accent_text;
	} tele[4];
	int ntele = 0;
	tele[ntele].txt = app->stats.clock_str;
	tele[ntele].show_dot = false;
	tele[ntele].dot_active = false;
	tele[ntele].accent_text = true;
	ntele++;

	if (app->stats.has_bat) {
		tele[ntele].txt = bat_txt;
		tele[ntele].show_dot = false;
		tele[ntele].dot_active = false;
		tele[ntele].accent_text = false;
		ntele++;
	}

	tele[ntele].txt = net_txt;
	tele[ntele].show_dot = true;
	tele[ntele].dot_active = app->stats.net_up;
	tele[ntele].accent_text = false;
	ntele++;

	tele[ntele].txt = cpu_ram;
	tele[ntele].show_dot = false;
	tele[ntele].dot_active = false;
	tele[ntele].accent_text = false;
	ntele++;

	double tx = right_limit - 6.0;
	cairo_select_font_face(cr, "DejaVu Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
	cairo_set_font_size(cr, 11.0);

	for (int i = 0; i < ntele; i++) {
		cairo_text_extents(cr, tele[i].txt, &ext);
		double dot_pad = tele[i].show_dot ? 12.0 : 0.0;
		double pw = ext.width + 18.0 + dot_pad;
		double px = tx - pw;
		if (px < left_limit) {
			break;
		}
		rounded_rect_path(cr, px, pill_y, pw, pill_h, radius);
		set_source_hex(cr, ZYRECA_SURF_HEX, 1.0);
		cairo_fill_preserve(cr);
		set_source_hex(cr, ZYRECA_BORDER_INACTIVE_HEX, 0.7);
		cairo_set_line_width(cr, 1.0);
		cairo_stroke(cr);

		if (tele[i].show_dot) {
			set_source_hex(cr, tele[i].dot_active ? ZYRECA_ACCENT_HEX : ZYRECA_MUTED_HEX, 1.0);
			cairo_arc(cr, px + 11.0, pill_y + pill_h * 0.5, 3.0, 0.0, 6.2831853);
			cairo_fill(cr);
		}
		set_source_hex(cr, tele[i].accent_text ? ZYRECA_ACCENT_HEX : ZYRECA_TEXT_HEX, 0.95);
		cairo_move_to(cr, px + 9.0 + dot_pad,
			pill_y + (pill_h - ext.height) * 0.5 - ext.y_bearing);
		cairo_show_text(cr, tele[i].txt);
		tx = px - gap;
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
	struct bar_app *app = data;
	zwlr_layer_surface_v1_ack_configure(ls, serial);
	app->width = (width > 0) ? (int)width : 1280;
	app->height = (height > 0) ? (int)height : ZYRECA_BAR_HEIGHT;
	app->configured = true;
	app->needs_redraw = true;
}

static void layer_surface_closed(void *data, struct zwlr_layer_surface_v1 *ls) {
	(void)ls;
	struct bar_app *app = data;
	app->running = false;
}

static const struct zwlr_layer_surface_v1_listener layer_surface_listener = {
	.configure = layer_surface_configure,
	.closed = layer_surface_closed,
};

static void pointer_enter(void *data, struct wl_pointer *pointer, uint32_t serial,
		struct wl_surface *surface, wl_fixed_t sx, wl_fixed_t sy) {
	(void)pointer;
	(void)serial;
	(void)surface;
	struct bar_app *app = data;
	app->pointer_inside = true;
	app->pointer_x = wl_fixed_to_double(sx);
	app->pointer_y = wl_fixed_to_double(sy);
	int idx = find_hover_button(app, app->pointer_x, app->pointer_y);
	if (idx != app->hover_idx) {
		app->hover_idx = idx;
		app->needs_redraw = true;
	}
}

static void pointer_leave(void *data, struct wl_pointer *pointer, uint32_t serial,
		struct wl_surface *surface) {
	(void)pointer;
	(void)serial;
	(void)surface;
	struct bar_app *app = data;
	app->pointer_inside = false;
	if (app->hover_idx != -1) {
		app->hover_idx = -1;
		app->needs_redraw = true;
	}
}

static void pointer_motion(void *data, struct wl_pointer *pointer, uint32_t time,
		wl_fixed_t sx, wl_fixed_t sy) {
	(void)pointer;
	(void)time;
	struct bar_app *app = data;
	app->pointer_x = wl_fixed_to_double(sx);
	app->pointer_y = wl_fixed_to_double(sy);
	int idx = find_hover_button(app, app->pointer_x, app->pointer_y);
	if (idx != app->hover_idx) {
		app->hover_idx = idx;
		app->needs_redraw = true;
	}
}

static void pointer_button(void *data, struct wl_pointer *pointer, uint32_t serial,
		uint32_t time, uint32_t button, uint32_t state) {
	(void)pointer;
	(void)serial;
	(void)time;
	struct bar_app *app = data;
	if (state != WL_POINTER_BUTTON_STATE_PRESSED || button != ZYRECA_BTN_LEFT) {
		return;
	}
	int idx = find_hover_button(app, app->pointer_x, app->pointer_y);
	if (idx >= 0 && idx < app->num_buttons) {
		run_action(app->buttons[idx].action);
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
	struct bar_app *app = data;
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
	struct bar_app *app = data;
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
		app->seat_ver = bind_ver;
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

static void cleanup_app(struct bar_app *app) {
	for (int i = 0; i < BAR_SHM_SLOTS; i++) {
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

	struct bar_app app;
	memset(&app, 0, sizeof(app));
	for (int i = 0; i < BAR_SHM_SLOTS; i++) {
		app.slots[i].fd = -1;
	}
	app.hover_idx = -1;
	app.running = true;

	app.display = wl_display_connect(NULL);
	if (!app.display) {
		fprintf(stderr, "zyreca-bar: failed to connect to Wayland display\n");
		return 1;
	}
	app.registry = wl_display_get_registry(app.display);
	wl_registry_add_listener(app.registry, &registry_listener, &app);
	wl_display_roundtrip(app.display);
	wl_display_roundtrip(app.display);

	if (!app.compositor || !app.shm || !app.layer_shell) {
		fprintf(stderr, "zyreca-bar: missing required Wayland globals (compositor/shm/layer_shell)\n");
		cleanup_app(&app);
		return 1;
	}

	app.surface = wl_compositor_create_surface(app.compositor);
	app.layer_surface = zwlr_layer_shell_v1_get_layer_surface(
		app.layer_shell, app.surface, NULL,
		ZWLR_LAYER_SHELL_V1_LAYER_TOP, "zyreca-bar");
	if (!app.surface || !app.layer_surface) {
		fprintf(stderr, "zyreca-bar: failed to create layer surface\n");
		cleanup_app(&app);
		return 1;
	}

	zwlr_layer_surface_v1_set_size(app.layer_surface, 0, ZYRECA_BAR_HEIGHT);
	zwlr_layer_surface_v1_set_anchor(app.layer_surface,
		ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
		ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
		ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
	zwlr_layer_surface_v1_set_exclusive_zone(app.layer_surface, ZYRECA_BAR_HEIGHT);
	zwlr_layer_surface_v1_set_keyboard_interactivity(app.layer_surface,
		ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
	zwlr_layer_surface_v1_add_listener(app.layer_surface, &layer_surface_listener, &app);
	wl_surface_commit(app.surface);

	update_telemetry(&app.stats);
	uint64_t next_refresh = monotonic_ms() + 2000ULL;

	while (app.running && !g_stop_signal) {
		if (app.needs_redraw && app.configured) {
			render_bar(&app);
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

		uint64_t now = monotonic_ms();
		int timeout_ms = (now >= next_refresh) ? 0 : (int)(next_refresh - now);
		if (timeout_ms > 2000) {
			timeout_ms = 2000;
		}

		struct pollfd pfd = {
			.fd = wl_display_get_fd(app.display),
			.events = POLLIN,
			.revents = 0,
		};
		int ret = poll(&pfd, 1, timeout_ms);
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

		now = monotonic_ms();
		if (now >= next_refresh) {
			update_telemetry(&app.stats);
			app.needs_redraw = true;
			next_refresh = now + 2000ULL;
		}
	}

	cleanup_app(&app);
	return 0;
}
