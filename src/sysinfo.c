/* sysinfo: a card about this computer, with BoB.
   Memory, disk, CPU, how long it has been on, and how busy it is.

   Usage:  sysinfo

   Where does the information come from? Linux shows it as text files:
     /proc/cpuinfo   the processor        /proc/meminfo   memory
     /proc/uptime    seconds since boot   /proc/loadavg   how busy
   and statvfs() tells how full a disk is. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/sysinfo.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include "bobui.h"

#define LINES 14
static char line[LINES][512];
static int nline = 0;

static void add(const char *label, const char *value) {
    if (nline < LINES)
        snprintf(line[nline++], sizeof line[0], "\033[1;32m%-9s\033[0m %s", label, value);
}

/* a bar like ███████░░░ 70%, green / yellow / red depending on how full */
static const char *bar(double part, double whole) {
    static char b[4][160];
    static int next = 0;
    char *s = b[next];
    next = (next + 1) % 4;
    int pct = whole > 0 ? (int)(100 * part / whole + 0.5) : 0;
    int full = pct / 10, color = pct < 60 ? 32 : pct < 85 ? 33 : 31;
    int n = snprintf(s, 160, "\033[%dm", color);
    for (int i = 0; i < 10; i++) n += snprintf(s + n, 160 - n, i < full ? "█" : "\033[90m░\033[%dm", color);
    snprintf(s + n, 160 - n, "\033[0m %3d%%", pct);
    return s;
}

/* 1536 MB -> "1.5 GB" */
static const char *size(double mb) {
    static char b[4][32];
    static int next = 0;
    char *s = b[next];
    next = (next + 1) % 4;
    if (mb >= 1024) snprintf(s, 32, "%.1f GB", mb / 1024);
    else snprintf(s, 32, "%.0f MB", mb);
    return s;
}

/* a value from /proc/meminfo, in MB */
static double meminfo(const char *key) {
    FILE *f = fopen("/proc/meminfo", "r");
    char l[256];
    double v = -1;
    while (f && fgets(l, sizeof l, f))
        if (strncmp(l, key, strlen(key)) == 0 && l[strlen(key)] == ':') { v = atof(l + strlen(key) + 1) / 1024; break; }
    if (f) fclose(f);
    return v;
}

int main(void) {
    struct utsname u;
    uname(&u);
    struct sysinfo si;
    sysinfo(&si);
    double unit = si.mem_unit ? si.mem_unit : 1;

    /* the processor: its name, and how many cores */
    char cpu[128] = "";
    FILE *f = fopen("/proc/cpuinfo", "r");
    char l[512];
    while (f && fgets(l, sizeof l, f)) {
        if (!cpu[0] && (strncmp(l, "model name", 10) == 0 || strncmp(l, "Model", 5) == 0)) {
            char *p = strchr(l, ':');
            if (p) { p++; while (*p == ' ') p++; snprintf(cpu, sizeof cpu, "%s", p); cpu[strcspn(cpu, "\n")] = 0; }
        }
    }
    if (f) fclose(f);
    /* shorten it: "Intel(R) Core(TM) i5-8250U CPU @ 1.60GHz" -> "Intel Core i5-8250U @ 1.60GHz" */
    static const char *const junk[] = { "(R)", "(TM)", "(tm)", " CPU", " Processor", " processor" };
    for (int i = 0; i < 6; i++) {
        char *p;
        while ((p = strstr(cpu, junk[i]))) memmove(p, p + strlen(junk[i]), strlen(p + strlen(junk[i])) + 1);
    }
    char *p2;
    while ((p2 = strstr(cpu, "  "))) memmove(p2, p2 + 1, strlen(p2));
    if (strlen(cpu) > 30) cpu[30] = '\0';
    long cores = sysconf(_SC_NPROCESSORS_ONLN);

    /* uptime in words */
    long up = si.uptime, d = up / 86400, h = up / 3600 % 24, m = up / 60 % 60;
    char upt[64];
    if (d) snprintf(upt, sizeof upt, "%ld day%s %ld hour%s", d, d == 1 ? "" : "s", h, h == 1 ? "" : "s");
    else if (h) snprintf(upt, sizeof upt, "%ld hour%s %ld minute%s", h, h == 1 ? "" : "s", m, m == 1 ? "" : "s");
    else snprintf(upt, sizeof upt, "%ld minute%s", m, m == 1 ? "" : "s");

    /* memory: "available" counts what Linux can free up (caches) */
    double total = si.totalram * unit / 1048576.0;
    double avail = meminfo("MemAvailable");
    if (avail < 0) avail = si.freeram * unit / 1048576.0;
    double used = total - avail;

    char v[256];
    snprintf(line[nline++], sizeof line[0], "\033[1;97m%s\033[0m  \033[90m%s %s (%s)\033[0m",   /* the title line */
             u.nodename, u.sysname, u.release, u.machine);
    add("", "\033[90m─────────────────────────────────────\033[0m");
    snprintf(v, sizeof v, "%s  \033[90m(%ld core%s)\033[0m", cpu[0] ? cpu : "?", cores, cores == 1 ? "" : "s");
    add("CPU", v);
    snprintf(v, sizeof v, "%s  \033[90m%s of %s\033[0m", bar(used, total), size(used), size(total));
    add("Memory", v);
    if (si.totalswap) {
        double st = si.totalswap * unit / 1048576.0, sf = si.freeswap * unit / 1048576.0;
        snprintf(v, sizeof v, "%s  \033[90m%s of %s\033[0m", bar(st - sf, st), size(st - sf), size(st));
        add("Swap", v);
    }
    const char *disks[2] = { "/", "/root" };
    for (int i = 0; i < 2; i++) {               /* the main disk, and the home disk if it's a different one */
        struct statvfs fs, root;
        if (statvfs(disks[i], &fs) != 0 || fs.f_blocks == 0) continue;
        if (i == 1 && statvfs("/", &root) == 0 && root.f_fsid == fs.f_fsid) continue;
        double t = (double)fs.f_blocks * fs.f_frsize / 1048576.0, fr = (double)fs.f_bavail * fs.f_frsize / 1048576.0;
        snprintf(v, sizeof v, "%s  \033[90m%s of %s\033[0m", bar(t - fr, t), size(t - fr), size(t));
        add(i == 0 ? "Disk /" : "Disk home", v);
    }
    add("Up for", upt);
    double load = si.loads[0] / 65536.0;
    snprintf(v, sizeof v, "%.2f %s  \033[90m(%u programs running)\033[0m", load,
             load < cores * 0.5 ? "\033[32mrelaxed\033[0m" : load < cores ? "\033[33mbusy\033[0m" : "\033[31mvery busy\033[0m",
             (unsigned)si.procs);
    add("Load", v);

    /* BoB on the left, the lines next to him. His mood: is the computer OK? */
    enum ui_mood mood = used / total > 0.9 || load > cores ? UI_SAD : UI_HAPPY;
    int start = (8 - nline) / 2;
    if (start < 0) start = 0;
    int rows = nline > 8 ? nline : 8;
    printf("\n");
    for (int r = 0; r < rows; r++) {
        printf("  ");
        if (r < 8) ui_bob_row(mood, r); else printf("%16s", "");
        int i = r - start;
        if (nline > 8) i = r;
        if (i >= 0 && i < nline) printf("   %s", line[i]);
        printf("\033[0m\n");
    }
    printf("\n");
    return 0;
}
