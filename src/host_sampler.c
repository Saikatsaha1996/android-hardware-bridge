#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/sysinfo.h>
#ifndef SI_LOAD_SHIFT
#define SI_LOAD_SHIFT 16
#endif
#include <time.h>
#include <unistd.h>

#define MAXCPU 64
#define HZ 100.0
static char root[PATH_MAX];
static void atomic_write(const char *rel, const char *buf) {
    char path[PATH_MAX], tmp[PATH_MAX];
    snprintf(path,sizeof(path),"%s/tree%s",root,rel);
    snprintf(tmp,sizeof(tmp),"%s.tmp.%ld",path,(long)getpid());
    int fd=open(tmp,O_WRONLY|O_CREAT|O_TRUNC|O_CLOEXEC,0644);
    if(fd<0) return;
    size_t n=strlen(buf), off=0;
    while(off<n){ssize_t w=write(fd,buf+off,n-off);if(w<0){if(errno==EINTR)continue;break;}off+=(size_t)w;}
    fchmod(fd,0644); close(fd); rename(tmp,path);
}
static double boot_seconds(void){struct timespec ts;if(clock_gettime(CLOCK_BOOTTIME,&ts))clock_gettime(CLOCK_MONOTONIC,&ts);return ts.tv_sec+ts.tv_nsec/1e9;}
static long long read_ll(const char *p){FILE*f=fopen(p,"r");if(!f)return -1;long long v=-1;if(fscanf(f,"%lld",&v)!=1)v=-1;fclose(f);return v;}
static int cpu_online(int c){char p[256];snprintf(p,sizeof(p),"/sys/devices/system/cpu/cpu%d/online",c);long long v=read_ll(p);return c==0?1:(v<0?1:(int)v);}
static long long idle_us(int c){char pat[256];snprintf(pat,sizeof(pat),"/sys/devices/system/cpu/cpu%d/cpuidle/state*/time",c);glob_t g={0};long long sum=0;int found=0;if(glob(pat,0,NULL,&g)==0){for(size_t i=0;i<g.gl_pathc;i++){long long v=read_ll(g.gl_pathv[i]);if(v>=0){sum+=v;found=1;}}}globfree(&g);return found?sum:-1;}
/* Linux sysinfo(2) exposes the kernel load averages independently of the
 * restricted /proc/loadavg pathname on Android. Values use SI_LOAD_SHIFT. */
static void emit_loadavg(void) {
    struct sysinfo si;
    if (sysinfo(&si) != 0) return;
    const double scale = (double)(1U << SI_LOAD_SHIFT);
    unsigned running = 0, visible = 0;
    FILE *ps = popen("ps -A -o stat=", "r");
    if (ps) {
        char state[128];
        while (fgets(state, sizeof(state), ps)) {
            char *q = state;
            while (*q == ' ' || *q == '\t') q++;
            if (!*q || *q == '\n') continue;
            visible++;
            if (*q == 'R') running++;
        }
        pclose(ps);
    }
    if (!visible) visible = (unsigned)si.procs;
    char line[256];
    snprintf(line, sizeof(line), "%.2f %.2f %.2f %u/%u %u\n",
        si.loads[0] / scale, si.loads[1] / scale, si.loads[2] / scale,
        running, visible, (unsigned)getpid());
    atomic_write("/proc/loadavg", line);
}

/*
 * /proc/vmstat fallback for unrooted Android.
 *
 * If the real kernel file is readable, preserve it verbatim (this includes
 * pgfault/pgmajfault/pgpgin/out, pswpin/out and pgscan and pgsteal counters).
 * If Android denies it, only export page gauges that can be derived from
 * readable /proc/meminfo fields. Event counters cannot be reconstructed from
 * meminfo and are deliberately omitted rather than invented or zero-filled.
 */
static long long meminfo_kb(const char *key) {
    const char *override = getenv("ANDROID_HW_MEMINFO_SOURCE");
    const char *path = (override && *override) ? override : "/proc/meminfo";
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    char line[256], name[80], unit[32];
    long long value;
    long long result = -1;
    while (fgets(line, sizeof(line), f)) {
        name[0] = unit[0] = '\0'; value = -1;
        if (sscanf(line, "%79[^:]: %lld %31s", name, &value, unit) >= 2 &&
            strcmp(name, key) == 0) {
            result = value;
            break;
        }
    }
    fclose(f);
    return result;
}

static int copy_readable_vmstat(const char *path, char *out, size_t cap) {
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    size_t n = fread(out, 1, cap - 1, f);
    int ok = !ferror(f) && n > 0;
    fclose(f);
    if (ok) out[n] = '\0';
    return ok;
}

static void emit_vmstat(void) {
    char native[32768];

    /* Prefer the real Android kernel vmstat whenever readable. */
    const char *force_fallback = getenv("ANDROID_HW_FORCE_VMSTAT_FALLBACK");
    if ((!force_fallback || strcmp(force_fallback, "1") != 0) &&
        copy_readable_vmstat("/proc/vmstat", native, sizeof(native))) {
        atomic_write("/proc/vmstat", native);
        atomic_write("/proc/vmstat.status",
            "source=native /proc/vmstat\n"
            "complete=yes\n");
        return;
    }

    long page_size = sysconf(_SC_PAGESIZE);
    if (page_size <= 0)
        page_size = 4096;

    /*
     * These are gauges derivable from Android /proc/meminfo.
     * Values are converted from kB to base pages.
     * Do not fabricate cumulative event counters.
     */
    const struct {
        const char *mem;
        const char *vm;
    } items[] = {
        {"MemFree",        "nr_free_pages"},
        {"Active(anon)",   "nr_active_anon"},
        {"Inactive(anon)", "nr_inactive_anon"},
        {"Active(file)",   "nr_active_file"},
        {"Inactive(file)", "nr_inactive_file"},
        {"Unevictable",    "nr_unevictable"},

        {"Mapped",         "nr_mapped"},
        {"Shmem",          "nr_shmem"},
        {"Dirty",          "nr_dirty"},
        {"Writeback",      "nr_writeback"},

        {"SReclaimable",   "nr_slab_reclaimable"},
        {"SUnreclaim",     "nr_slab_unreclaimable"},

        {"PageTables",     "nr_page_table_pages"},
        {"KernelStack",    "nr_kernel_stack"},
        {"SwapCached",     "nr_swapcached"},
    };

    char out[4096] = {0};
    size_t off = 0;

    for (size_t i = 0; i < sizeof(items) / sizeof(items[0]); i++) {
        long long kb = meminfo_kb(items[i].mem);
        if (kb < 0)
            continue;

        long long pages = (kb * 1024LL) / page_size;

        int n = snprintf(out + off, sizeof(out) - off,
                         "%s %lld\n", items[i].vm, pages);

        if (n < 0 || (size_t)n >= sizeof(out) - off)
            break;

        off += (size_t)n;
    }

    if (off > 0) {
        atomic_write("/proc/vmstat", out);

        atomic_write("/proc/vmstat.status",
            "source=/proc/meminfo\n"
            "complete=no\n"
            "available=nr_free_pages,nr_active_anon,nr_inactive_anon,"
            "nr_active_file,nr_inactive_file,nr_unevictable,"
            "nr_mapped,nr_shmem,nr_dirty,nr_writeback,"
            "nr_slab_reclaimable,nr_slab_unreclaimable,"
            "nr_page_table_pages,nr_kernel_stack,nr_swapcached\n"
            "unavailable=pgfault,pgmajfault,pgpgin,pgpgout,"
            "pswpin,pswpout,pgscan_*,pgsteal_*\n");
    } else {
        /* Remove stale data if neither source is readable. */
        char stale[PATH_MAX];
        snprintf(stale, sizeof(stale), "%s/tree/proc/vmstat", root);
        unlink(stale);

        atomic_write("/proc/vmstat.status",
            "source=unavailable\n"
            "complete=no\n"
            "reason=/proc/vmstat and /proc/meminfo unavailable\n");
    }
}

static void emit_stats(void) {
    double up = boot_seconds();
    long long idle[MAXCPU];
    int online[MAXCPU], ncp = 0;
    long long agg_user = 0, agg_idle = 0;
    char out[16384], cores[14000];
    size_t off = 0, coff = 0;

    for (int c = 0; c < MAXCPU; c++) {
        char p[256];
        snprintf(p, sizeof(p), "/sys/devices/system/cpu/cpu%d", c);
        if (access(p, F_OK)) break;
        online[c] = cpu_online(c);
        idle[c] = idle_us(c);
        ncp++;
    }

    /* Linux /proc/stat CPU counters are per-CPU cumulative ticks. CLOCK_BOOTTIME
     * gives the elapsed wall clock; cpuidle state times provide measured idle.
     * Busy time is the remainder. Android does not expose user/system splits to
     * this app, so busy ticks are placed in user (not fabricated across fields). */
    long long total_per_cpu = (long long)(up * HZ);
    for (int c = 0; c < ncp; c++) {
        long long id = idle[c] >= 0 ? idle[c] / 10000 : 0;
        if (id > total_per_cpu) id = total_per_cpu;
        long long busy = total_per_cpu - id;
        if (!online[c]) { busy = 0; id = 0; }
        coff += (size_t)snprintf(cores + coff, sizeof(cores) - coff,
            "cpu%d %lld 0 0 %lld 0 0 0 0 0 0\n", c, busy, id);
        agg_user += busy;
        agg_idle += id;
    }

    off += (size_t)snprintf(out + off, sizeof(out) - off,
        "cpu %lld 0 0 %lld 0 0 0 0 0 0\n", agg_user, agg_idle);
    if (coff < sizeof(out) - off) {
        memcpy(out + off, cores, coff);
        off += coff;
        out[off] = 0;
    }
    atomic_write("/proc/stat", out);

    double idle_sec = 0;
    for (int c = 0; c < ncp; c++) if (idle[c] >= 0) idle_sec += idle[c] / 1000000.0;
    char u[128];
    snprintf(u, sizeof(u), "%.2f %.2f\n", up, idle_sec);
    atomic_write("/proc/uptime", u);

    char btime[128];
    snprintf(btime, sizeof(btime), "btime %lld\n", (long long)time(NULL) - (long long)up);
    /* append btime after CPU rows; standard parsers ignore unknown trailing rows */
    size_t used = strlen(out);
    if (used + strlen(btime) < sizeof(out)) strcat(out, btime);
    atomic_write("/proc/stat", out);

    emit_loadavg();
    emit_vmstat();
}
int main(int argc,char**argv){const char*r=getenv("ANDROID_HW_BRIDGE");if(argc>1)r=argv[1];if(!r||!*r)r="/tmp/android-hw-bridge";snprintf(root,sizeof(root),"%s",r);char p[PATH_MAX];snprintf(p,sizeof(p),"%s/tree/proc",root);mkdir(p,0755);int once=argc>2&&!strcmp(argv[2],"once");do{emit_stats();if(once)break;sleep(1);}while(1);return 0;}
