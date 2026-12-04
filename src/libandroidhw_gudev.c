
#define _GNU_SOURCE

#include <dlfcn.h>
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

typedef struct _GUdevClient GUdevClient;
typedef struct _GUdevDevice GUdevDevice;
typedef struct _GList {
    void *data;
    struct _GList *next, *prev;
} GList;

typedef int gboolean;
typedef unsigned int guint;
typedef unsigned long long guint64;
typedef long long gint64;
typedef int gint;
typedef double gdouble;

struct fake_attr {
    char name[128];
    char value[4096];
};

struct fake_device {
    GUdevDevice *real;
    char action[16];
    struct fake_attr attrs[64];
    unsigned attr_count;
    struct fake_device *next;
};

struct client_node {
    GUdevClient *client;
    struct client_node *next;
};

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static struct fake_device *devices;
static struct client_node *clients;
static pthread_t worker;
static int worker_started;

static struct timespec last_mtime;
static off_t last_size = -1;

static const char *rootdir(void)
{
    const char *p = getenv("ANDROID_HW_BRIDGE");
    return p && *p ? p : "/tmp/android-hw-bridge";
}

static void battery_dir(char *out, size_t n)
{
    snprintf(out, n, "%s/tree/sys/class/power_supply/battery",
             rootdir());
}

static int is_battery_path(const char *p)
{
    return p &&
        (!strcmp(p, "/sys/class/power_supply/battery") ||
         !strcmp(p, "/sys/devices/virtual/power_supply/battery"));
}

/* Read regular files and sysfs-style files without fseek/ftell. */
static char *read_file(const char *path)
{
    FILE *f = fopen(path, "re");
    if (!f) return NULL;

    size_t cap = 4096;
    size_t len = 0;

    char *buf = malloc(cap);
    if (!buf) {
        fclose(f);
        return NULL;
    }

    for (;;) {
        if (len + 2048 + 1 > cap) {
            size_t newcap = cap * 2;
            char *tmp = realloc(buf, newcap);

            if (!tmp) {
                free(buf);
                fclose(f);
                return NULL;
            }

            buf = tmp;
            cap = newcap;
        }

        size_t n = fread(buf + len, 1, cap - len - 1, f);
        len += n;

        if (n == 0) break;
    }

    if (ferror(f)) {
        free(buf);
        fclose(f);
        return NULL;
    }

    fclose(f);
    buf[len] = '\0';

    while (len &&
           (buf[len - 1] == '\n' || buf[len - 1] == '\r')) {
        buf[--len] = '\0';
    }

    return buf;
}

static char *read_attr(const char *attr)
{
    char dir[4096];
    char path[8192];

    if (!attr || strchr(attr, '/'))
        return NULL;

    battery_dir(dir, sizeof(dir));
    snprintf(path, sizeof(path), "%s/%s", dir, attr);

    return read_file(path);
}

static struct fake_device *find_fake(GUdevDevice *d)
{
    struct fake_device *found = NULL;

    pthread_mutex_lock(&lock);

    for (struct fake_device *x = devices; x; x = x->next) {
        if (x->real == d) {
            found = x;
            break;
        }
    }

    pthread_mutex_unlock(&lock);
    return found;
}

static int is_fake(GUdevDevice *d)
{
    return find_fake(d) != NULL;
}

/* GUdev declarations */
GUdevClient *g_udev_client_new(const char * const *);
GList *g_udev_client_query_by_subsystem(GUdevClient *, const char *);
GUdevDevice *g_udev_client_query_by_subsystem_and_name(
    GUdevClient *, const char *, const char *);
GUdevDevice *g_udev_client_query_by_sysfs_path(
    GUdevClient *, const char *);

const char *g_udev_device_get_action(GUdevDevice *);
const char *g_udev_device_get_subsystem(GUdevDevice *);
const char *g_udev_device_get_devtype(GUdevDevice *);
const char *g_udev_device_get_name(GUdevDevice *);
const char *g_udev_device_get_number(GUdevDevice *);
const char *g_udev_device_get_sysfs_path(GUdevDevice *);
const char *g_udev_device_get_driver(GUdevDevice *);
const char *g_udev_device_get_property(GUdevDevice *, const char *);

/* Use the ABI-compatible borrowed key-array return type. */
const char * const *g_udev_device_get_property_keys(GUdevDevice *);
const char *g_udev_device_get_sysfs_attr(GUdevDevice *, const char *);
const char *g_udev_device_get_sysfs_attr_uncached(
    GUdevDevice *, const char *);
const char * const *g_udev_device_get_sysfs_attr_keys(GUdevDevice *);

gboolean g_udev_device_has_property(GUdevDevice *, const char *);
gboolean g_udev_device_has_sysfs_attr(GUdevDevice *, const char *);

GUdevDevice *g_udev_device_get_parent(GUdevDevice *);
GUdevDevice *g_udev_device_get_parent_with_subsystem(
    GUdevDevice *, const char *);

gboolean g_udev_device_get_is_initialized(GUdevDevice *);
guint64 g_udev_device_get_seqnum(GUdevDevice *);
guint64 g_udev_device_get_usec_since_initialized(GUdevDevice *);

const char *g_udev_device_get_device_file(GUdevDevice *);
const char * const *g_udev_device_get_device_file_symlinks(GUdevDevice *);

unsigned long g_udev_device_get_device_number(GUdevDevice *);
gint g_udev_device_get_device_type(GUdevDevice *);

const char * const *g_udev_device_get_tags(GUdevDevice *);
const char * const *g_udev_device_get_current_tags(GUdevDevice *);

gboolean g_udev_device_get_property_as_boolean(GUdevDevice *, const char *);
gint g_udev_device_get_property_as_int(GUdevDevice *, const char *);
guint64 g_udev_device_get_property_as_uint64(GUdevDevice *, const char *);
gdouble g_udev_device_get_property_as_double(GUdevDevice *, const char *);
char **g_udev_device_get_property_as_strv(GUdevDevice *, const char *);

gboolean g_udev_device_get_sysfs_attr_as_boolean(
    GUdevDevice *, const char *);
gint g_udev_device_get_sysfs_attr_as_int(GUdevDevice *, const char *);
guint64 g_udev_device_get_sysfs_attr_as_uint64(
    GUdevDevice *, const char *);
gdouble g_udev_device_get_sysfs_attr_as_double(
    GUdevDevice *, const char *);
char **g_udev_device_get_sysfs_attr_as_strv(
    GUdevDevice *, const char *);

void g_object_unref(void *);
void g_signal_emit_by_name(void *, const char *, ...);
guint g_idle_add(gboolean (*)(void *), void *);

#define RESOLVE(name) static __typeof__(&name) real_##name

RESOLVE(g_udev_client_new);
RESOLVE(g_udev_client_query_by_subsystem);
RESOLVE(g_udev_client_query_by_subsystem_and_name);
RESOLVE(g_udev_client_query_by_sysfs_path);

RESOLVE(g_udev_device_get_action);
RESOLVE(g_udev_device_get_subsystem);
RESOLVE(g_udev_device_get_devtype);
RESOLVE(g_udev_device_get_name);
RESOLVE(g_udev_device_get_number);
RESOLVE(g_udev_device_get_sysfs_path);
RESOLVE(g_udev_device_get_driver);
RESOLVE(g_udev_device_get_property);
RESOLVE(g_udev_device_get_property_keys);
RESOLVE(g_udev_device_get_sysfs_attr);
RESOLVE(g_udev_device_get_sysfs_attr_uncached);
RESOLVE(g_udev_device_get_sysfs_attr_keys);
RESOLVE(g_udev_device_has_property);
RESOLVE(g_udev_device_has_sysfs_attr);
RESOLVE(g_udev_device_get_parent);
RESOLVE(g_udev_device_get_parent_with_subsystem);
RESOLVE(g_udev_device_get_is_initialized);
RESOLVE(g_udev_device_get_seqnum);
RESOLVE(g_udev_device_get_usec_since_initialized);
RESOLVE(g_udev_device_get_device_file);
RESOLVE(g_udev_device_get_device_file_symlinks);
RESOLVE(g_udev_device_get_device_number);
RESOLVE(g_udev_device_get_device_type);
RESOLVE(g_udev_device_get_tags);
RESOLVE(g_udev_device_get_current_tags);
RESOLVE(g_udev_device_get_property_as_boolean);
RESOLVE(g_udev_device_get_property_as_int);
RESOLVE(g_udev_device_get_property_as_uint64);
RESOLVE(g_udev_device_get_property_as_double);
RESOLVE(g_udev_device_get_property_as_strv);
RESOLVE(g_udev_device_get_sysfs_attr_as_boolean);
RESOLVE(g_udev_device_get_sysfs_attr_as_int);
RESOLVE(g_udev_device_get_sysfs_attr_as_uint64);
RESOLVE(g_udev_device_get_sysfs_attr_as_double);
RESOLVE(g_udev_device_get_sysfs_attr_as_strv);
RESOLVE(g_object_unref);
RESOLVE(g_signal_emit_by_name);
RESOLVE(g_idle_add);

#undef RESOLVE

static void resolve(void)
{
#define R(x) do { \
    if (!real_##x) \
        real_##x = dlsym(RTLD_NEXT, #x); \
} while (0)

    R(g_udev_client_new);
    R(g_udev_client_query_by_subsystem);
    R(g_udev_client_query_by_subsystem_and_name);
    R(g_udev_client_query_by_sysfs_path);

    R(g_udev_device_get_action);
    R(g_udev_device_get_subsystem);
    R(g_udev_device_get_devtype);
    R(g_udev_device_get_name);
    R(g_udev_device_get_number);
    R(g_udev_device_get_sysfs_path);
    R(g_udev_device_get_driver);
    R(g_udev_device_get_property);
    R(g_udev_device_get_property_keys);
    R(g_udev_device_get_sysfs_attr);
    R(g_udev_device_get_sysfs_attr_uncached);
    R(g_udev_device_get_sysfs_attr_keys);
    R(g_udev_device_has_property);
    R(g_udev_device_has_sysfs_attr);
    R(g_udev_device_get_parent);
    R(g_udev_device_get_parent_with_subsystem);
    R(g_udev_device_get_is_initialized);
    R(g_udev_device_get_seqnum);
    R(g_udev_device_get_usec_since_initialized);
    R(g_udev_device_get_device_file);
    R(g_udev_device_get_device_file_symlinks);
    R(g_udev_device_get_device_number);
    R(g_udev_device_get_device_type);
    R(g_udev_device_get_tags);
    R(g_udev_device_get_current_tags);
    R(g_udev_device_get_property_as_boolean);
    R(g_udev_device_get_property_as_int);
    R(g_udev_device_get_property_as_uint64);
    R(g_udev_device_get_property_as_double);
    R(g_udev_device_get_property_as_strv);
    R(g_udev_device_get_sysfs_attr_as_boolean);
    R(g_udev_device_get_sysfs_attr_as_int);
    R(g_udev_device_get_sysfs_attr_as_uint64);
    R(g_udev_device_get_sysfs_attr_as_double);
    R(g_udev_device_get_sysfs_attr_as_strv);
    R(g_object_unref);
    R(g_signal_emit_by_name);
    R(g_idle_add);

#undef R
}

static GUdevDevice *make_fake(GUdevClient *client, const char *action)
{
    resolve();

    if (!real_g_udev_client_query_by_sysfs_path)
        return NULL;

    GUdevDevice *d =
        real_g_udev_client_query_by_sysfs_path(
            client, "/sys/devices/system/cpu/cpu0");

    if (!d) return NULL;

    struct fake_device *f = calloc(1, sizeof(*f));

    if (!f) {
        if (real_g_object_unref)
            real_g_object_unref(d);
        return NULL;
    }

    f->real = d;

    if (action)
        snprintf(f->action, sizeof(f->action), "%s", action);

    pthread_mutex_lock(&lock);
    f->next = devices;
    devices = f;
    pthread_mutex_unlock(&lock);

    return d;
}

static const char *property_value(
    GUdevDevice *device, const char *key)
{
    if (!find_fake(device) || !key)
        return NULL;

    char *u = read_attr("uevent");
    if (!u) return NULL;

    static __thread char value[4096];

    size_t n = strlen(key);
    char *save = NULL;

    for (char *line = strtok_r(u, "\n", &save);
         line;
         line = strtok_r(NULL, "\n", &save)) {

        if (!strncmp(line, key, n) && line[n] == '=') {
            snprintf(value, sizeof(value), "%s", line + n + 1);
            free(u);
            return value;
        }
    }

    free(u);
    return NULL;
}

static const char *cached_attr(
    GUdevDevice *device, const char *key)
{
    struct fake_device *f = find_fake(device);

    if (!f || !key)
        return NULL;

    char *fresh = read_attr(key);
    if (!fresh) return NULL;

    pthread_mutex_lock(&lock);

    unsigned i;

    for (i = 0; i < f->attr_count; i++) {
        if (!strcmp(f->attrs[i].name, key))
            break;
    }

    if (i == f->attr_count) {
        if (f->attr_count >= 64) {
            pthread_mutex_unlock(&lock);
            free(fresh);
            return NULL;
        }

        f->attr_count++;

        snprintf(f->attrs[i].name,
                 sizeof(f->attrs[i].name), "%s", key);
    }

    snprintf(f->attrs[i].value,
             sizeof(f->attrs[i].value), "%s", fresh);

    const char *result = f->attrs[i].value;

    pthread_mutex_unlock(&lock);

    free(fresh);
    return result;
}

/* These key arrays remain valid for the process lifetime. */
static const char * const *attr_keys(void)
{
    static char *keys[64];
    static int initialized;

    if (initialized)
        return (const char * const *)keys;

    char dir[4096];
    battery_dir(dir, sizeof(dir));

    DIR *dp = opendir(dir);
    if (!dp)
        return (const char * const *)keys;

    size_t n = 0;
    struct dirent *de;

    while ((de = readdir(dp)) && n < 62) {
        if (de->d_name[0] == '.')
            continue;

        keys[n] = strdup(de->d_name);
        if (keys[n])
            n++;
    }

    closedir(dp);
    initialized = 1;

    return (const char * const *)keys;
}

static const char * const *property_keys(void)
{
    static char *keys[64];
    static int initialized;

    if (initialized)
        return (const char * const *)keys;

    char *u = read_attr("uevent");
    if (!u)
        return (const char * const *)keys;

    char *save = NULL;
    size_t n = 0;

    for (char *line = strtok_r(u, "\n", &save);
         line && n < 63;
         line = strtok_r(NULL, "\n", &save)) {

        char *eq = strchr(line, '=');
        if (!eq) continue;

        *eq = '\0';
        keys[n] = strdup(line);

        if (keys[n])
            n++;
    }

    free(u);
    initialized = 1;

    return (const char * const *)keys;
}

static gboolean emit_event_idle(void *data)
{
    struct event_data {
        GUdevClient *client;
        GUdevDevice *device;
    } *e = data;

    if (real_g_signal_emit_by_name)
        real_g_signal_emit_by_name(
            e->client, "uevent", "change", e->device);

    if (real_g_object_unref)
        real_g_object_unref(e->device);

    free(e);
    return 0;
}

static void emit_to_clients(void)
{
    struct client_node *snapshot[32];
    size_t n = 0;

    pthread_mutex_lock(&lock);

    for (struct client_node *x = clients;
         x && n < 32;
         x = x->next) {
        snapshot[n++] = x;
    }

    pthread_mutex_unlock(&lock);

    for (size_t i = 0; i < n; i++) {
        GUdevClient *c = snapshot[i]->client;

        GUdevDevice *d = make_fake(c, "change");
        if (!d) continue;

        struct event_data {
            GUdevClient *client;
            GUdevDevice *device;
        } *e = malloc(sizeof(*e));

        if (!e) {
            if (real_g_object_unref)
                real_g_object_unref(d);
            continue;
        }

        e->client = c;
        e->device = d;

        if (real_g_idle_add)
            real_g_idle_add(emit_event_idle, e);
        else
            emit_event_idle(e);
    }
}

static void *watch_thread(void *unused)
{
    (void)unused;

    while (1) {
        char dir[4096];
        char path[8192];

        battery_dir(dir, sizeof(dir));
        snprintf(path, sizeof(path), "%s/uevent", dir);

        struct stat st;

        if (stat(path, &st) == 0) {
            int changed =
                last_size < 0 ||
                st.st_size != last_size ||
                st.st_mtim.tv_sec != last_mtime.tv_sec ||
                st.st_mtim.tv_nsec != last_mtime.tv_nsec;

            last_size = st.st_size;
            last_mtime = st.st_mtim;

            if (changed)
                emit_to_clients();
        }

        usleep(500000);
    }

    return NULL;
}

GUdevClient *g_udev_client_new(
    const char * const *subsystems)
{
    resolve();

    GUdevClient *c =
        real_g_udev_client_new
            ? real_g_udev_client_new(subsystems)
            : NULL;

    if (!c) return NULL;

    int wants = !subsystems;

    if (subsystems) {
        for (size_t i = 0; subsystems[i]; i++) {
            if (!strcmp(subsystems[i], "power_supply"))
                wants = 1;
        }
    }

    if (wants) {
        struct client_node *n = calloc(1, sizeof(*n));

        if (n) {
            n->client = c;

            pthread_mutex_lock(&lock);
            n->next = clients;
            clients = n;
            pthread_mutex_unlock(&lock);
        }

        if (!worker_started) {
            char dir[4096];
            char path[8192];

            battery_dir(dir, sizeof(dir));
            snprintf(path, sizeof(path), "%s/uevent", dir);

            struct stat st;

            if (stat(path, &st) == 0) {
                last_mtime = st.st_mtim;
                last_size = st.st_size;
            }

            if (pthread_create(&worker, NULL,
                               watch_thread, NULL) == 0) {
                pthread_detach(worker);
                worker_started = 1;
            }
        }
    }

    return c;
}

GList *g_udev_client_query_by_subsystem(
    GUdevClient *c, const char *subsystem)
{
    resolve();

    if (!subsystem || strcmp(subsystem, "power_supply")) {
        return real_g_udev_client_query_by_subsystem
            ? real_g_udev_client_query_by_subsystem(c, subsystem)
            : NULL;
    }

    GUdevDevice *d = make_fake(c, NULL);
    if (!d) return NULL;

    GList *l = calloc(1, sizeof(*l));

    if (!l) {
        if (real_g_object_unref)
            real_g_object_unref(d);
        return NULL;
    }

    l->data = d;
    return l;
}

GUdevDevice *g_udev_client_query_by_subsystem_and_name(
    GUdevClient *c, const char *s, const char *n)
{
    resolve();

    if (s && !strcmp(s, "power_supply") &&
        n && !strcmp(n, "battery")) {
        return make_fake(c, NULL);
    }

    return real_g_udev_client_query_by_subsystem_and_name
        ? real_g_udev_client_query_by_subsystem_and_name(c, s, n)
        : NULL;
}

GUdevDevice *g_udev_client_query_by_sysfs_path(
    GUdevClient *c, const char *p)
{
    resolve();

    if (is_battery_path(p))
        return make_fake(c, NULL);

    return real_g_udev_client_query_by_sysfs_path
        ? real_g_udev_client_query_by_sysfs_path(c, p)
        : NULL;
}

#define FAKE_STR(fn, fallback) \
const char *fn(GUdevDevice *d) { \
    resolve(); \
    if (is_fake(d)) return fallback; \
    return real_##fn ? real_##fn(d) : NULL; \
}

FAKE_STR(g_udev_device_get_subsystem, "power_supply")
FAKE_STR(g_udev_device_get_devtype, NULL)
FAKE_STR(g_udev_device_get_name, "battery")
FAKE_STR(g_udev_device_get_number, NULL)
FAKE_STR(g_udev_device_get_sysfs_path, "/sys/class/power_supply/battery")
FAKE_STR(g_udev_device_get_driver, NULL)
FAKE_STR(g_udev_device_get_device_file, NULL)

#undef FAKE_STR

gint g_udev_device_get_device_type(GUdevDevice *d)
{
    resolve();

    if (is_fake(d)) return 0;

    return real_g_udev_device_get_device_type
        ? real_g_udev_device_get_device_type(d) : 0;
}

const char *g_udev_device_get_action(GUdevDevice *d)
{
    resolve();

    struct fake_device *f = find_fake(d);

    if (f)
        return f->action[0] ? f->action : NULL;

    return real_g_udev_device_get_action
        ? real_g_udev_device_get_action(d) : NULL;
}

const char *g_udev_device_get_sysfs_attr(
    GUdevDevice *d, const char *a)
{
    resolve();

    if (is_fake(d))
        return cached_attr(d, a);

    return real_g_udev_device_get_sysfs_attr
        ? real_g_udev_device_get_sysfs_attr(d, a) : NULL;
}

const char *g_udev_device_get_sysfs_attr_uncached(
    GUdevDevice *d, const char *a)
{
    resolve();

    if (is_fake(d))
        return cached_attr(d, a);

    return real_g_udev_device_get_sysfs_attr_uncached
        ? real_g_udev_device_get_sysfs_attr_uncached(d, a)
        : g_udev_device_get_sysfs_attr(d, a);
}

const char *g_udev_device_get_property(
    GUdevDevice *d, const char *k)
{
    resolve();

    if (is_fake(d))
        return property_value(d, k);

    return real_g_udev_device_get_property
        ? real_g_udev_device_get_property(d, k) : NULL;
}

gboolean g_udev_device_has_property(
    GUdevDevice *d, const char *k)
{
    return g_udev_device_get_property(d, k) != NULL;
}

gboolean g_udev_device_has_sysfs_attr(
    GUdevDevice *d, const char *k)
{
    return g_udev_device_get_sysfs_attr(d, k) != NULL;
}

const char * const *g_udev_device_get_property_keys(
    GUdevDevice *d)
{
    resolve();

    if (is_fake(d))
        return property_keys();

    return real_g_udev_device_get_property_keys
        ? real_g_udev_device_get_property_keys(d) : NULL;
}

const char * const *g_udev_device_get_sysfs_attr_keys(
    GUdevDevice *d)
{
    resolve();

    if (is_fake(d))
        return attr_keys();

    return real_g_udev_device_get_sysfs_attr_keys
        ? real_g_udev_device_get_sysfs_attr_keys(d) : NULL;
}

GUdevDevice *g_udev_device_get_parent(GUdevDevice *d)
{
    resolve();

    if (is_fake(d)) return NULL;

    return real_g_udev_device_get_parent
        ? real_g_udev_device_get_parent(d) : NULL;
}

GUdevDevice *g_udev_device_get_parent_with_subsystem(
    GUdevDevice *d, const char *s)
{
    resolve();

    if (is_fake(d)) return NULL;

    return real_g_udev_device_get_parent_with_subsystem
        ? real_g_udev_device_get_parent_with_subsystem(d, s)
        : NULL;
}

gboolean g_udev_device_get_is_initialized(GUdevDevice *d)
{
    resolve();

    if (is_fake(d)) return 1;

    return real_g_udev_device_get_is_initialized
        ? real_g_udev_device_get_is_initialized(d) : 0;
}

guint64 g_udev_device_get_seqnum(GUdevDevice *d)
{
    resolve();

    if (is_fake(d)) return 1;

    return real_g_udev_device_get_seqnum
        ? real_g_udev_device_get_seqnum(d) : 0;
}

guint64 g_udev_device_get_usec_since_initialized(
    GUdevDevice *d)
{
    resolve();

    if (is_fake(d)) return 0;

    return real_g_udev_device_get_usec_since_initialized
        ? real_g_udev_device_get_usec_since_initialized(d) : 0;
}

unsigned long g_udev_device_get_device_number(GUdevDevice *d)
{
    resolve();

    if (is_fake(d)) return 0;

    return real_g_udev_device_get_device_number
        ? real_g_udev_device_get_device_number(d) : 0;
}

const char * const *g_udev_device_get_device_file_symlinks(
    GUdevDevice *d)
{
    resolve();

    if (is_fake(d)) return NULL;

    return real_g_udev_device_get_device_file_symlinks
        ? real_g_udev_device_get_device_file_symlinks(d) : NULL;
}

const char * const *g_udev_device_get_tags(GUdevDevice *d)
{
    resolve();

    if (is_fake(d)) return NULL;

    return real_g_udev_device_get_tags
        ? real_g_udev_device_get_tags(d) : NULL;
}

const char * const *g_udev_device_get_current_tags(
    GUdevDevice *d)
{
    resolve();

    if (is_fake(d)) return NULL;

    return real_g_udev_device_get_current_tags
        ? real_g_udev_device_get_current_tags(d) : NULL;
}

gint g_udev_device_get_sysfs_attr_as_int(
    GUdevDevice *d, const char *a)
{
    const char *s = g_udev_device_get_sysfs_attr(d, a);
    return s ? atoi(s) : 0;
}

guint64 g_udev_device_get_sysfs_attr_as_uint64(
    GUdevDevice *d, const char *a)
{
    const char *s = g_udev_device_get_sysfs_attr(d, a);
    return s ? strtoull(s, NULL, 10) : 0;
}

gdouble g_udev_device_get_sysfs_attr_as_double(
    GUdevDevice *d, const char *a)
{
    const char *s = g_udev_device_get_sysfs_attr(d, a);
    return s ? strtod(s, NULL) : 0.0;
}

gboolean g_udev_device_get_sysfs_attr_as_boolean(
    GUdevDevice *d, const char *a)
{
    const char *s = g_udev_device_get_sysfs_attr(d, a);

    return s &&
        (!strcmp(s, "1") ||
         !strcasecmp(s, "true") ||
         !strcasecmp(s, "yes"));
}

gint g_udev_device_get_property_as_int(
    GUdevDevice *d, const char *k)
{
    const char *s = g_udev_device_get_property(d, k);
    return s ? atoi(s) : 0;
}

guint64 g_udev_device_get_property_as_uint64(
    GUdevDevice *d, const char *k)
{
    const char *s = g_udev_device_get_property(d, k);
    return s ? strtoull(s, NULL, 10) : 0;
}

gdouble g_udev_device_get_property_as_double(
    GUdevDevice *d, const char *k)
{
    const char *s = g_udev_device_get_property(d, k);
    return s ? strtod(s, NULL) : 0.0;
}

gboolean g_udev_device_get_property_as_boolean(
    GUdevDevice *d, const char *k)
{
    const char *s = g_udev_device_get_property(d, k);

    return s &&
        (!strcmp(s, "1") ||
         !strcasecmp(s, "true") ||
         !strcasecmp(s, "yes"));
}

char **g_udev_device_get_property_as_strv(
    GUdevDevice *d, const char *k)
{
    const char *s = g_udev_device_get_property(d, k);

    char **v = calloc(2, sizeof(char *));

    if (s && v)
        v[0] = strdup(s);

    return v;
}

char **g_udev_device_get_sysfs_attr_as_strv(
    GUdevDevice *d, const char *k)
{
    const char *s = g_udev_device_get_sysfs_attr(d, k);

    char **v = calloc(2, sizeof(char *));

    if (s && v)
        v[0] = strdup(s);

    return v;
}

/* Do not remove fake mappings when a reference is released. */
void g_object_unref(void *obj)
{
    resolve();

    if (real_g_object_unref)
        real_g_object_unref(obj);
}
