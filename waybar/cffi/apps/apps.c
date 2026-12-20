// Waybar module: logos of the windows on the current niri workspace.
//
// For terminals, shows the logo of the program in the foreground (nvim,
// claude, ...), found through /proc. A program gets a logo when the icon theme,
// or ~/.config/waybar/icons, has an icon with the same name as its process.
//
// niri's event stream says when windows change. Nothing announces a program
// starting inside a terminal, so that part is polled once per second.

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <glib-unix.h>
#include <json-glib/json-glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#include "waybar_cffi_module.h"

const size_t wbcffi_version = 2;

static const char *const TERMINALS[] = {"kitty", "Alacritty", "foot", NULL};
static const char *const SHELLS[] = {"zsh", "bash", "fish", "sh", "dash", "nu", NULL};

typedef struct {
  gint64 id;
  int pid;
  char *app_id;
  char *title;
  gboolean focused, urgent;
  int col, row;
  int rank, siblings;  // creation order among the windows of the same process
  char *icon;  // icon currently displayed
  GtkWidget *button;
} Win;

typedef struct {
  GtkWidget *box;
  int icon_size;
  GPtrArray *wins;  // Win*, in display order
  int event_fd;
  guint event_src, refresh_src, reconnect_src, tick_src;
} Apps;

static void win_free(gpointer p) {
  Win *w = p;
  g_free(w->app_id);
  g_free(w->title);
  g_free(w->icon);
  g_free(w);
}

/* ---------- /proc ---------- */

typedef struct {
  char comm[64];
  int pgrp, session, tpgid;
} Proc;

static gboolean proc_read(int pid, Proc *out) {
  char path[64], buf[512];
  snprintf(path, sizeof path, "/proc/%d/stat", pid);
  int fd = open(path, O_RDONLY | O_CLOEXEC);
  if (fd < 0) return FALSE;
  ssize_t n = read(fd, buf, sizeof buf - 1);
  close(fd);
  if (n <= 0) return FALSE;
  buf[n] = 0;
  // "pid (comm) state ppid pgrp session tty tpgid": comm may contain ')'
  char *open_p = strchr(buf, '('), *close_p = strrchr(buf, ')');
  if (!open_p || !close_p || close_p < open_p) return FALSE;
  *close_p = 0;
  g_strlcpy(out->comm, open_p + 1, sizeof out->comm);
  return sscanf(close_p + 1, " %*c %*d %d %d %*d %d", &out->pgrp, &out->session, &out->tpgid) == 3;
}

// Children of every thread of pid
static GArray *proc_children(int pid) {
  GArray *kids = g_array_new(FALSE, FALSE, sizeof(int));
  char *dir_path = g_strdup_printf("/proc/%d/task", pid);
  GDir *dir = g_dir_open(dir_path, 0, NULL);
  const char *tid;
  while (dir && (tid = g_dir_read_name(dir))) {
    char *path = g_build_filename(dir_path, tid, "children", NULL), *txt = NULL;
    if (g_file_get_contents(path, &txt, NULL, NULL)) {
      for (char *p = txt, *end;; p = end) {
        int kid = strtol(p, &end, 10);
        if (end == p) break;
        g_array_append_val(kids, kid);
      }
      g_free(txt);
    }
    g_free(path);
  }
  if (dir) g_dir_close(dir);
  g_free(dir_path);
  return kids;
}

/* ---------- icons ---------- */

static gboolean has_icon(const char *name) {
  // Not gtk_icon_theme_has_icon(): it misses loose files such as icons/claude.svg
  GtkIconInfo *info = gtk_icon_theme_lookup_icon(gtk_icon_theme_get_default(), name, 32, 0);
  if (!info) return FALSE;
  g_object_unref(info);
  return TRUE;
}

// Icon for pid or, failing that, for a descendant in the same foreground job
// (git commit -> nvim). NULL if there is none.
static char *job_icon(int pid, int pgrp, int depth) {
  Proc p;
  if (!proc_read(pid, &p) || p.pgrp != pgrp) return NULL;
  if (*p.comm && !strchr(p.comm, '/') && !g_strv_contains(SHELLS, p.comm) && has_icon(p.comm))
    return g_strdup(p.comm);
  char *icon = NULL;
  if (depth > 0) {
    GArray *kids = proc_children(pid);
    for (guint i = 0; i < kids->len && !icon; i++)
      icon = job_icon(g_array_index(kids, int, i), pgrp, depth - 1);
    g_array_unref(kids);
  }
  return icon;
}

typedef struct {
  int tpgid;
  int number;  // KITTY_WINDOW_ID: grows with each terminal kitty creates
} Term;

static int term_number(int pid) {
  static const char KEY[] = "KITTY_WINDOW_ID=";
  char *path = g_strdup_printf("/proc/%d/environ", pid), *env = NULL;
  gsize len = 0;
  int number = -1;
  if (g_file_get_contents(path, &env, &len, NULL))
    for (char *p = env; p < env + len; p += strlen(p) + 1)
      if (g_str_has_prefix(p, KEY)) number = atoi(p + sizeof KEY - 1);
  g_free(env);
  g_free(path);
  return number;
}

static gint term_cmp(gconstpointer a, gconstpointer b) {
  return ((const Term *)a)->number - ((const Term *)b)->number;
}

// Icon of the program running in a terminal window, NULL if it is just a shell
// or if unsure. One process can own several windows. With as many terminals as
// windows there are no tabs or splits, so both lists match in creation order.
// Otherwise, only answer if every terminal runs the same program.
static char *terminal_icon(int pid, int rank, int siblings) {
  GArray *kids = proc_children(pid);
  GArray *terms = g_array_new(FALSE, FALSE, sizeof(Term));
  gboolean numbered = TRUE;
  for (guint i = 0; i < kids->len; i++) {
    int kid = g_array_index(kids, int, i);
    Proc p;
    // What runs in a terminal leads its own session; helpers do not
    if (!proc_read(kid, &p) || p.session != kid || p.tpgid <= 0) continue;
    Term t = {p.tpgid, term_number(kid)};
    if (t.number < 0) numbered = FALSE;
    g_array_append_val(terms, t);
  }
  g_array_unref(kids);

  char *icon = NULL;
  if (numbered && (int)terms->len == siblings && rank < siblings) {
    g_array_sort(terms, term_cmp);
    int job = g_array_index(terms, Term, rank).tpgid;
    icon = job_icon(job, job, 4);
  } else {
    for (guint i = 0; i < terms->len; i++) {
      int job = g_array_index(terms, Term, i).tpgid;
      char *found = job_icon(job, job, 4);
      if (i > 0 && g_strcmp0(found, icon) != 0) {
        g_free(found);
        g_clear_pointer(&icon, g_free);
        break;
      }
      g_free(icon);
      icon = found;
    }
  }
  g_array_unref(terms);
  return icon;
}

static char *app_icon(const char *app_id) {
  if (*app_id && has_icon(app_id)) return g_strdup(app_id);
  char *lower = g_ascii_strdown(app_id, -1);
  if (*lower && has_icon(lower)) return lower;
  g_free(lower);

  char *desktop = g_strconcat(app_id, ".desktop", NULL), *icon = NULL;
  GKeyFile *kf = g_key_file_new();
  char *rel = g_build_filename("applications", desktop, NULL);
  if (g_key_file_load_from_data_dirs(kf, rel, NULL, G_KEY_FILE_NONE, NULL))
    icon = g_key_file_get_string(kf, "Desktop Entry", "Icon", NULL);
  g_key_file_unref(kf);
  g_free(rel);
  g_free(desktop);
  if (icon && (*icon == '/' || has_icon(icon))) return icon;
  g_free(icon);
  return g_strdup("application-x-executable");
}

static char *win_icon(const Win *w) {
  char *icon = NULL;
  if (w->pid > 0 && g_strv_contains(TERMINALS, w->app_id))
    icon = terminal_icon(w->pid, w->rank, w->siblings);
  return icon ? icon : app_icon(w->app_id);
}

/* ---------- niri IPC ---------- */

static int niri_connect(void) {
  const char *path = g_getenv("NIRI_SOCKET");
  struct sockaddr_un addr = {.sun_family = AF_UNIX};
  if (!path || strlen(path) >= sizeof addr.sun_path) return -1;
  strcpy(addr.sun_path, path);
  int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd < 0) return -1;
  // Never freeze the bar if niri does not answer
  struct timeval tv = {.tv_usec = 500000};
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
  if (connect(fd, (struct sockaddr *)&addr, sizeof addr) < 0) {
    close(fd);
    return -1;
  }
  return fd;
}

static gboolean niri_send(int fd, const char *request) {
  size_t len = strlen(request);
  return send(fd, request, len, MSG_NOSIGNAL) == (ssize_t)len;
}

// Sends one request (a JSON line) and returns the parsed reply, or NULL
static JsonParser *niri_request(const char *request) {
  int fd = niri_connect();
  if (fd < 0) return NULL;
  GString *reply = g_string_new(NULL);
  if (niri_send(fd, request)) {
    char buf[8192];
    ssize_t n;
    while ((n = recv(fd, buf, sizeof buf, 0)) > 0) {
      g_string_append_len(reply, buf, n);
      if (buf[n - 1] == '\n') break;
    }
  }
  close(fd);
  JsonParser *parser = json_parser_new();
  if (!json_parser_load_from_data(parser, reply->str, reply->len, NULL) ||
      !json_parser_get_root(parser) || !JSON_NODE_HOLDS_OBJECT(json_parser_get_root(parser)))
    g_clear_object(&parser);
  g_string_free(reply, TRUE);
  return parser;
}

// The value inside {"Ok": {"<kind>": value}}
static JsonNode *reply_value(JsonParser *parser, const char *kind) {
  if (!parser) return NULL;
  JsonNode *ok = json_object_get_member(json_node_get_object(json_parser_get_root(parser)), "Ok");
  if (!ok || !JSON_NODE_HOLDS_OBJECT(ok)) return NULL;
  return json_object_get_member(json_node_get_object(ok), kind);
}

static const char *get_str(JsonObject *o, const char *key) {
  return json_object_get_string_member_with_default(o, key, "");
}

static gboolean get_bool(JsonObject *o, const char *key) {
  return json_object_get_boolean_member_with_default(o, key, FALSE);
}

static gint64 get_int(JsonObject *o, const char *key) {
  return json_object_get_int_member_with_default(o, key, -1);
}

/* ---------- state ---------- */

// Name of the output this bar is on, matched by position. NULL if unknown.
static char *bar_output(Apps *a) {
  GdkWindow *gw = gtk_widget_get_window(gtk_widget_get_toplevel(a->box));
  GdkDisplay *display = gtk_widget_get_display(a->box);
  if (!gw || gdk_display_get_n_monitors(display) < 2) return NULL;
  GdkMonitor *mon = gdk_display_get_monitor_at_window(display, gw);
  if (!mon) return NULL;
  GdkRectangle geo;
  gdk_monitor_get_geometry(mon, &geo);

  char *name = NULL;
  JsonParser *parser = niri_request("\"Outputs\"\n");
  JsonNode *node = reply_value(parser, "Outputs");
  if (node && JSON_NODE_HOLDS_OBJECT(node)) {
    JsonObjectIter it;
    const char *key;
    JsonNode *val;
    json_object_iter_init(&it, json_node_get_object(node));
    while (!name && json_object_iter_next(&it, &key, &val)) {
      JsonNode *log = json_object_get_member(json_node_get_object(val), "logical");
      if (!log || !JSON_NODE_HOLDS_OBJECT(log)) continue;
      JsonObject *l = json_node_get_object(log);
      if (get_int(l, "x") == geo.x && get_int(l, "y") == geo.y) name = g_strdup(key);
    }
  }
  g_clear_object(&parser);
  return name;
}

// Visible workspace on this bar's output, or the focused one. -1 on failure.
static gint64 current_workspace(Apps *a) {
  gint64 id = -1;
  JsonParser *parser = niri_request("\"Workspaces\"\n");
  JsonNode *node = reply_value(parser, "Workspaces");
  if (node && JSON_NODE_HOLDS_ARRAY(node)) {
    char *output = bar_output(a);
    JsonArray *arr = json_node_get_array(node);
    for (guint i = 0; i < json_array_get_length(arr); i++) {
      JsonObject *o = json_array_get_object_element(arr, i);
      if (output ? get_bool(o, "is_active") && !strcmp(get_str(o, "output"), output)
                 : get_bool(o, "is_focused"))
        id = get_int(o, "id");
    }
    g_free(output);
  }
  g_clear_object(&parser);
  return id;
}

static gint win_cmp(gconstpointer pa, gconstpointer pb) {
  const Win *a = *(Win *const *)pa, *b = *(Win *const *)pb;
  if (a->col != b->col) return a->col < b->col ? -1 : 1;
  if (a->row != b->row) return a->row < b->row ? -1 : 1;
  return a->id < b->id ? -1 : a->id > b->id;
}

static GPtrArray *load_windows(gint64 workspace) {
  JsonParser *parser = niri_request("\"Windows\"\n");
  JsonNode *node = reply_value(parser, "Windows");
  GPtrArray *wins = NULL;
  if (node && JSON_NODE_HOLDS_ARRAY(node)) {
    wins = g_ptr_array_new_with_free_func(win_free);
    JsonArray *arr = json_node_get_array(node);
    for (guint i = 0; i < json_array_get_length(arr); i++) {
      JsonObject *o = json_array_get_object_element(arr, i);
      if (get_int(o, "workspace_id") != workspace) continue;
      Win *w = g_new0(Win, 1);
      w->id = get_int(o, "id");
      w->pid = get_int(o, "pid");
      w->app_id = g_strdup(get_str(o, "app_id"));
      w->title = g_strdup(get_str(o, "title"));
      w->focused = get_bool(o, "is_focused");
      w->urgent = get_bool(o, "is_urgent");
      for (guint j = 0; j < json_array_get_length(arr); j++) {
        JsonObject *other = json_array_get_object_element(arr, j);
        if (get_int(other, "pid") != w->pid) continue;
        w->siblings++;
        if (get_int(other, "id") < w->id) w->rank++;
      }
      w->col = w->row = G_MAXINT;  // floating windows go last
      JsonNode *layout = json_object_get_member(o, "layout");
      if (layout && JSON_NODE_HOLDS_OBJECT(layout)) {
        JsonNode *pos =
            json_object_get_member(json_node_get_object(layout), "pos_in_scrolling_layout");
        if (pos && JSON_NODE_HOLDS_ARRAY(pos) &&
            json_array_get_length(json_node_get_array(pos)) == 2) {
          w->col = json_array_get_int_element(json_node_get_array(pos), 0);
          w->row = json_array_get_int_element(json_node_get_array(pos), 1);
        }
      }
      g_ptr_array_add(wins, w);
    }
    g_ptr_array_sort(wins, win_cmp);
  }
  g_clear_object(&parser);
  return wins;
}

/* ---------- widgets ---------- */

static void on_click(GtkButton *button, gpointer data) {
  (void)data;
  gint64 *id = g_object_get_data(G_OBJECT(button), "window-id");
  char *req = g_strdup_printf(
      "{\"Action\":{\"FocusWindow\":{\"id\":%" G_GINT64_FORMAT "}}}\n", *id);
  JsonParser *parser = niri_request(req);
  g_clear_object(&parser);
  g_free(req);
}

static void set_class(GtkWidget *widget, const char *name, gboolean on) {
  GtkStyleContext *ctx = gtk_widget_get_style_context(widget);
  if (on)
    gtk_style_context_add_class(ctx, name);
  else
    gtk_style_context_remove_class(ctx, name);
}

static void update_icon(Apps *a, Win *w) {
  char *icon = win_icon(w);
  if (g_strcmp0(icon, w->icon) == 0) {
    g_free(icon);
    return;
  }
  g_free(w->icon);
  w->icon = icon;
  GtkWidget *image = gtk_bin_get_child(GTK_BIN(w->button));
  GIcon *gicon;
  if (*icon == '/') {
    GFile *file = g_file_new_for_path(icon);
    gicon = g_file_icon_new(file);
    g_object_unref(file);
  } else {
    gicon = g_themed_icon_new(icon);
  }
  gtk_image_set_from_gicon(GTK_IMAGE(image), gicon, GTK_ICON_SIZE_MENU);
  gtk_image_set_pixel_size(GTK_IMAGE(image), a->icon_size);
  g_object_unref(gicon);
}

static void refresh(Apps *a) {
  gint64 workspace = current_workspace(a);
  if (workspace < 0) return;
  GPtrArray *wins = load_windows(workspace);
  if (!wins) return;

  // Reuse the buttons of windows still there, so a click is never lost to a
  // rebuild in the middle of it
  for (guint i = 0; i < wins->len; i++) {
    Win *w = g_ptr_array_index(wins, i);
    for (guint j = 0; j < a->wins->len; j++) {
      Win *old = g_ptr_array_index(a->wins, j);
      if (old->id != w->id) continue;
      w->button = g_steal_pointer(&old->button);
      w->icon = g_steal_pointer(&old->icon);
      break;
    }
    if (!w->button) {
      w->button = gtk_button_new();
      gtk_button_set_relief(GTK_BUTTON(w->button), GTK_RELIEF_NONE);
      gtk_container_add(GTK_CONTAINER(w->button), gtk_image_new());
      gint64 *id = g_new(gint64, 1);
      *id = w->id;
      g_object_set_data_full(G_OBJECT(w->button), "window-id", id, g_free);
      g_signal_connect(w->button, "clicked", G_CALLBACK(on_click), NULL);
      gtk_box_pack_start(GTK_BOX(a->box), w->button, FALSE, FALSE, 0);
      gtk_widget_show_all(w->button);
    }
    gtk_box_reorder_child(GTK_BOX(a->box), w->button, i);
    gtk_widget_set_tooltip_text(w->button, w->title);
    set_class(w->button, "focused", w->focused);
    set_class(w->button, "urgent", w->urgent);
    update_icon(a, w);
  }
  for (guint j = 0; j < a->wins->len; j++) {
    Win *old = g_ptr_array_index(a->wins, j);
    if (old->button) gtk_widget_destroy(old->button);
  }
  g_ptr_array_unref(a->wins);
  a->wins = wins;
  gtk_widget_set_visible(a->box, wins->len > 0);
}

static gboolean on_refresh(gpointer data) {
  Apps *a = data;
  a->refresh_src = 0;
  refresh(a);
  return G_SOURCE_REMOVE;
}

// Events come in bursts: handle them together
static void queue_refresh(Apps *a) {
  if (!a->refresh_src) a->refresh_src = g_timeout_add(30, on_refresh, a);
}

static gboolean on_tick(gpointer data) {
  Apps *a = data;
  for (guint i = 0; i < a->wins->len; i++) {
    Win *w = g_ptr_array_index(a->wins, i);
    if (g_strv_contains(TERMINALS, w->app_id)) update_icon(a, w);
  }
  return G_SOURCE_CONTINUE;
}

/* ---------- event stream ---------- */

static gboolean on_reconnect(gpointer data);

static gboolean on_event(gint fd, GIOCondition cond, gpointer data) {
  (void)cond;
  Apps *a = data;
  char buf[8192];
  ssize_t n = recv(fd, buf, sizeof buf, MSG_DONTWAIT);
  if (n > 0) {
    // The content does not matter, only that something changed
    queue_refresh(a);
    return G_SOURCE_CONTINUE;
  }
  if (n < 0 && (errno == EAGAIN || errno == EINTR)) return G_SOURCE_CONTINUE;
  close(a->event_fd);
  a->event_fd = -1;
  a->event_src = 0;
  if (!a->reconnect_src) a->reconnect_src = g_timeout_add_seconds(2, on_reconnect, a);
  return G_SOURCE_REMOVE;
}

static gboolean start_events(Apps *a) {
  int fd = niri_connect();
  if (fd < 0) return FALSE;
  if (!niri_send(fd, "\"EventStream\"\n")) {
    close(fd);
    return FALSE;
  }
  a->event_fd = fd;
  a->event_src = g_unix_fd_add(fd, G_IO_IN | G_IO_HUP | G_IO_ERR, on_event, a);
  return TRUE;
}

static gboolean on_reconnect(gpointer data) {
  Apps *a = data;
  if (!start_events(a)) return G_SOURCE_CONTINUE;
  a->reconnect_src = 0;
  return G_SOURCE_REMOVE;
}

/* ---------- waybar interface ---------- */

static void add_icon_dir(void) {
  GtkIconTheme *theme = gtk_icon_theme_get_default();
  char *dir = g_build_filename(g_get_user_config_dir(), "waybar", "icons", NULL);
  char **paths = NULL;
  gtk_icon_theme_get_search_path(theme, &paths, NULL);
  if (!paths || !g_strv_contains((const char *const *)paths, dir))
    gtk_icon_theme_prepend_search_path(theme, dir);
  g_strfreev(paths);
  g_free(dir);
}

void *wbcffi_init(const wbcffi_init_info *info, const wbcffi_config_entry *entries, size_t len) {
  // Waybar unloads this module on reload, but the types json-glib registers
  // live as long as the process: keep that library loaded.
  dlopen("libjson-glib-1.0.so.0", RTLD_LAZY | RTLD_NODELETE);

  Apps *a = g_new0(Apps, 1);
  a->event_fd = -1;
  a->icon_size = 20;
  a->wins = g_ptr_array_new_with_free_func(win_free);
  for (size_t i = 0; i < len; i++)
    if (!strcmp(entries[i].key, "icon-size")) a->icon_size = CLAMP(atoi(entries[i].value), 8, 128);

  add_icon_dir();
  a->box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_name(a->box, "apps");
  gtk_widget_set_no_show_all(a->box, TRUE);  // stays hidden while empty
  g_object_ref(a->box);
  gtk_container_add(info->get_root_widget(info->obj), a->box);

  if (!start_events(a)) a->reconnect_src = g_timeout_add_seconds(2, on_reconnect, a);
  a->tick_src = g_timeout_add_seconds(1, on_tick, a);
  queue_refresh(a);
  return a;
}

void wbcffi_deinit(void *instance) {
  Apps *a = instance;
  if (a->event_src) g_source_remove(a->event_src);
  if (a->refresh_src) g_source_remove(a->refresh_src);
  if (a->reconnect_src) g_source_remove(a->reconnect_src);
  if (a->tick_src) g_source_remove(a->tick_src);
  if (a->event_fd >= 0) close(a->event_fd);
  gtk_widget_destroy(a->box);
  g_object_unref(a->box);
  g_ptr_array_unref(a->wins);
  g_free(a);
}
