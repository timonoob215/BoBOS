/* usage: live system monitor for BoBOS (like `top`, in BoB green).
   Shows CPU (all, per core, and a graph of the last 40 seconds), memory,
   uptime, load, temperature (Pi) and the busiest programs. BoB watches too.
   Updates every second.
   Keys:  up/down pick a program   K stop it   M sort by memory   C sort by CPU   Q quit

   Where does the information come from? Linux shows it as text files:
     /proc/stat       CPU time counters        /proc/meminfo   memory
     /proc/uptime     seconds since boot       /proc/loadavg   load + processes
     /proc/<pid>/stat one file per running program
   We read them, wait a second, read them again, and compare. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <dirent.h>
#include <poll.h>
#include <termios.h>
#include <unistd.h>
#include <sys/utsname.h>
#include <time.h>

#define MAX_CPUS 64
#define MAX_PROCS 1024
#define BAR 30

#include <signal.h>
#include "bobui.h"          /* keys, the title bar, BoB */

/* ---------- CPU ---------- */
/* Each line of /proc/stat counts "ticks" spent working and idling since boot.
   CPU usage = how much of the time between two readings was NOT idle. */
struct cpu { unsigned long long total, idle; };
static struct cpu cpu_prev[MAX_CPUS + 1], cpu_now[MAX_CPUS + 1];
static int ncpus = 0;

static void read_cpus(void) {
    FILE *f = fopen("/proc/stat", "r");
    if (!f) return;
    char line[512];
    int i = 0;
    while (fgets(line, sizeof line, f) && strncmp(line, "cpu", 3) == 0 && i <= MAX_CPUS) {
        unsigned long long v[8] = { 0 };
        char *p = line;
        while (*p && !isspace((unsigned char)*p)) p++;       /* skip "cpu" / "cpu3" */
        sscanf(p, "%llu %llu %llu %llu %llu %llu %llu %llu",
               &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]);
        cpu_now[i].idle = v[3] + v[4];                       /* idle + waiting for disk */
        cpu_now[i].total = 0;
        for (int k = 0; k < 8; k++) cpu_now[i].total += v[k];
        i++;
    }
    fclose(f);
    ncpus = i - 1;                                           /* line 0 is "all CPUs" */
}

static double cpu_percent(int i) {
    unsigned long long dt = cpu_now[i].total - cpu_prev[i].total;
    unsigned long long di = cpu_now[i].idle - cpu_prev[i].idle;
    return dt ? 100.0 * (dt - di) / dt : 0.0;
}

/* ---------- processes ---------- */
struct proc { int pid; char name[32]; unsigned long long ticks; long rss_kb; double cpu; };
static struct proc procs[MAX_PROCS], prev_procs[MAX_PROCS];
static int nprocs = 0, nprev = 0;

static void read_procs(void) {
    memcpy(prev_procs, procs, sizeof(struct proc) * nprocs);
    nprev = nprocs;
    nprocs = 0;
    DIR *d = opendir("/proc");
    if (!d) return;
    struct dirent *e;
    long page_kb = sysconf(_SC_PAGESIZE) / 1024;
    while ((e = readdir(d)) != NULL && nprocs < MAX_PROCS) {
        if (!isdigit((unsigned char)e->d_name[0])) continue;   /* only numbers = programs */
        char path[300], buf[1024];
        snprintf(path, sizeof path, "/proc/%s/stat", e->d_name);
        FILE *f = fopen(path, "r");
        if (!f) continue;
        if (!fgets(buf, sizeof buf, f)) { fclose(f); continue; }
        fclose(f);
        /* format: pid (name) state ppid ... field 14 = utime, 15 = stime, 24 = rss */
        char *open = strchr(buf, '('), *close = strrchr(buf, ')');
        if (!open || !close) continue;
        struct proc *p = &procs[nprocs];
        p->pid = atoi(buf);
        int len = close - open - 1;
        if (len > 31) len = 31;
        memcpy(p->name, open + 1, len);
        p->name[len] = '\0';
        unsigned long utime = 0, stime = 0;
        long rss = 0;
        sscanf(close + 2, "%*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %lu %lu %*d %*d %*d %*d %*d %*d %*u %*u %ld",
               &utime, &stime, &rss);
        p->ticks = utime + stime;
        p->rss_kb = rss * page_kb;
        p->cpu = 0;
        for (int i = 0; i < nprev; i++)                      /* same program last second? */
            if (prev_procs[i].pid == p->pid) {
                unsigned long long dt = cpu_now[0].total - cpu_prev[0].total;
                if (dt && ncpus) p->cpu = 100.0 * (p->ticks - prev_procs[i].ticks) * ncpus / dt;
                break;
            }
        nprocs++;
    }
    closedir(d);
}

static int sort_mem = 0;                         /* M: sort by memory, C: by CPU */
static int by_usage(const void *a, const void *b) {
    const struct proc *x = a, *y = b;
    if (sort_mem && x->rss_kb != y->rss_kb) return x->rss_kb < y->rss_kb ? 1 : -1;
    if (x->cpu != y->cpu) return x->cpu < y->cpu ? 1 : -1;  /* most CPU first */
    return (y->rss_kb > x->rss_kb) - (y->rss_kb < x->rss_kb);/* then most memory */
}

/* ---------- small helpers ---------- */
static long meminfo(const char *key) {          /* value in kB, e.g. meminfo("MemTotal") */
    FILE *f = fopen("/proc/meminfo", "r");
    if (!f) return 0;
    char line[256];
    long v = 0;
    int kl = strlen(key);
    while (fgets(line, sizeof line, f))
        if (strncmp(line, key, kl) == 0 && line[kl] == ':') { v = atol(line + kl + 1); break; }
    fclose(f);
    return v;
}

static int color_for(double pct) { return pct < 50 ? 32 : pct < 80 ? 33 : 31; }

/* "[███████-------]  45%" in green, yellow or red */
static void bar(double pct) {
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    int fill = (int)(pct * BAR / 100 + 0.5);
    printf("\033[90m[\033[%dm", color_for(pct));
    for (int i = 0; i < BAR; i++) printf(i < fill ? "\xe2\x96\x88" : "\033[90m-");
    printf("\033[90m]\033[0m %5.1f%%", pct);
}

static void human(long kb, char *out, int size) {
    if (kb >= 1024 * 1024) snprintf(out, size, "%.1f GB", kb / 1048576.0);
    else if (kb >= 1024)   snprintf(out, size, "%.1f MB", kb / 1024.0);
    else                   snprintf(out, size, "%ld kB", kb);
}

/* ---------- the CPU graph: the last 40 seconds ---------- */
#define HIST 40
static double hist[HIST];                        /* hist[HIST-1] = now */

static void graph(int row, int col, int height) {
    /* each screen row is 2 "half steps" (▄ = half, █ = full), so height 4 = 8 steps */
    for (int r = 0; r < height; r++) {
        const char *label = r == 0 ? "100%" : r == height - 1 ? "  0%" : "    ";
        printf("\033[%d;%dH\033[90m%s \033[90m│", row + r, col, label);
        int lo = (height - 1 - r) * 2;               /* steps below this row */
        for (int i = 0; i < HIST; i++) {
            int steps = (int)(hist[i] * height * 2 / 100 + 0.5);
            printf("\033[%dm%s", color_for(hist[i]), steps >= lo + 2 ? "█" : steps == lo + 1 ? "▄" : " ");
        }
        printf("\033[0m");
    }
}

/* ---------- the screen (only shows, never changes anything) ---------- */
static int sel = 0;                             /* the program picked in the list */
static char note[160] = "";                     /* a message on the bottom line */

static void draw(void) {
    struct utsname u;
    uname(&u);
    int rows, cols;
    ui_size(&rows, &cols);
    double up = 0, l1 = 0, l5 = 0, l15 = 0;
    int running = 0, total_tasks = 0;
    FILE *f = fopen("/proc/uptime", "r");
    if (f) { if (fscanf(f, "%lf", &up) != 1) up = 0; fclose(f); }
    f = fopen("/proc/loadavg", "r");
    if (f) { if (fscanf(f, "%lf %lf %lf %d/%d", &l1, &l5, &l15, &running, &total_tasks) != 5) l1 = 0; fclose(f); }

    printf("\033[0m\033[2J");
    char right[200];
    snprintf(right, sizeof right, "%s  %s %s", u.nodename, u.machine, u.release);
    ui_titlebar(cols, "usage", right);

    int h = (int)up / 3600, m = ((int)up / 60) % 60, s = (int)up % 60;
    printf("\033[3;3H\033[32mUp\033[0m %dh %02dm %02ds   \033[32mLoad\033[0m %.2f %.2f %.2f   \033[32mTasks\033[0m %d (%d running)",
           h, m, s, l1, l5, l15, total_tasks, running);

    /* CPU: all of it, then the cores 2 per line, then the graph */
    double cpu = cpu_percent(0);
    printf("\033[5;3H\033[1mCPU\033[0m     "); bar(cpu);
    int row = 6;
    for (int i = 1; i <= ncpus && i <= 8; i += 2, row++) {
        printf("\033[%d;5H", row);
        for (int k = i; k < i + 2 && k <= ncpus; k++) {
            double p = cpu_percent(k);
            int fill = (int)(p * 10 / 100 + 0.5);
            printf("\033[90mcore %-2d \033[%dm", k - 1, color_for(p));
            for (int j = 0; j < 10; j++) printf(j < fill ? "█" : "\033[90m-");
            printf("\033[0m %3.0f%%    ", p);
        }
    }
    graph(row + 1, 3, 4);
    row += 6;

    /* memory */
    long total = meminfo("MemTotal"), avail = meminfo("MemAvailable");
    long used = total - avail;
    double mem = total ? 100.0 * used / total : 0;
    char a[32], b[32];
    human(used, a, sizeof a);
    human(total, b, sizeof b);
    printf("\033[%d;3H\033[1mMemory\033[0m  ", row); bar(mem);
    printf("  %s of %s", a, b);
    long swap_t = meminfo("SwapTotal");
    if (swap_t) {
        long swap_u = swap_t - meminfo("SwapFree");
        human(swap_u, a, sizeof a); human(swap_t, b, sizeof b);
        printf("\033[%d;3H\033[1mSwap\033[0m    ", ++row); bar(100.0 * swap_u / swap_t); printf("  %s of %s", a, b);
    }
    double temp = 0;                             /* temperature: only on real hardware like the Raspberry Pi */
    f = fopen("/sys/class/thermal/thermal_zone0/temp", "r");
    if (f) {
        long t = 0;
        if (fscanf(f, "%ld", &t) == 1 && t > 0) {
            temp = t / 1000.0;
            printf("\033[%d;3H\033[1mTemp\033[0m    ", ++row); bar(temp);     /* 100 C = full bar */
            printf("  %.1f C", temp);
        }
        fclose(f);
    }

    /* BoB keeps an eye on things (if there's room on the right) */
    if (cols >= 80) {
        enum ui_mood mood = UI_HAPPY;
        const char *say = "All calm! Your computer is relaxing.";
        if (cpu > 40) { mood = UI_SMUG; say = "Working nicely!"; }
        if (cpu > 85) { mood = UI_SAD; say = "Phew! The CPU is working really hard!"; }
        if (mem > 90) { mood = UI_SAD; say = "Memory is almost full! Close something?"; }
        if (temp > 75) { mood = UI_MAD; say = "It's getting HOT in here!"; }
        ui_bob(3, cols - 17, mood);
        ui_bubble(rows - 7, cols - 20, 17, 3, say);        /* low down, next to the program list */
    }

    /* the busiest programs: pick one with up/down, K stops it */
    qsort(procs, nprocs, sizeof(struct proc), by_usage);
    int list = rows - row - 5;
    if (list > 10) list = 10;
    if (list < 1) list = 1;
    if (sel >= nprocs) sel = nprocs - 1;
    if (sel < 0) sel = 0;
    row += 2;
    printf("\033[%d;3H\033[1;30;42m  PID  PROGRAM            %sCPU%%%s    %sMEMORY%s \033[0m", row,
           sort_mem ? "" : "\033[4m", sort_mem ? "" : "\033[24m", sort_mem ? "\033[4m" : "", sort_mem ? "\033[24m" : "");
    int first = sel >= list ? sel - list + 1 : 0;
    for (int i = first; i < nprocs && i < first + list; i++) {
        human(procs[i].rss_kb, a, sizeof a);
        printf("\033[%d;3H%s %5d  %-16.16s \033[%dm%6.1f\033[0m%s  %8s \033[0m", row + 1 + i - first,
               i == sel ? "\033[1;30;102m»" : " ", procs[i].pid, procs[i].name, i == sel ? 30 : color_for(procs[i].cpu),
               procs[i].cpu, i == sel ? "\033[1;30;102m" : "", a);
    }
    printf("\033[%d;3H", rows);
    if (note[0]) printf("%s", note);
    else printf("\033[32m↑↓\033[90m pick   \033[32mK\033[90m stop it   \033[32mM\033[90m sort by memory   \033[32mC\033[90m by CPU   \033[32mQ\033[90m quit\033[0m");
    fflush(stdout);
}

/* K: ask, then politely tell the program to stop (SIGTERM) */
static void stop_program(void) {
    int rows, cols;
    ui_size(&rows, &cols);
    struct proc p = procs[sel];
    printf("\033[%d;3H\033[1;33mstop '%s' (PID %d)? Y = yes, anything else = no\033[0m\033[K", rows, p.name, p.pid);
    int k = ui_key(-1);
    if (k != 'y' && k != 'Y') { note[0] = '\0'; snd("back"); return; }
    if (kill(p.pid, SIGTERM) == 0) { snprintf(note, sizeof note, "\033[32m■ asked %s to stop\033[0m", p.name); snd("bye"); }
    else {
        snd("error");
        snprintf(note, sizeof note, "\033[31m■ can't stop %s: it's not yours (try: sudo kill %d)\033[0m", p.name, p.pid);
    }
}

int main(void) {
    ui_start(0);
    read_cpus();
    memcpy(cpu_prev, cpu_now, sizeof cpu_now);
    read_procs();
    long next = 0;
    while (1) {
        /* INPUT: wait for a key, but at most until the next update (once a second) */
        struct timespec t;
        clock_gettime(CLOCK_MONOTONIC, &t);
        long now = t.tv_sec * 1000 + t.tv_nsec / 1000000;
        int k = ui_key(next > now ? (int)(next - now) : 0);
        if (k == 'q' || k == 'Q' || k == 3 || k == 27) break;
        if (ui_up(k) && sel > 0) sel--;
        if (ui_down(k)) sel++;
        if (k == 'm' || k == 'M') sort_mem = 1;
        if (k == 'c' || k == 'C') sort_mem = 0;
        if ((k == 'k' || k == 'K') && nprocs) { stop_program(); next = 0; }
        if (k && k != 'k' && k != 'K') note[0] = '\0';
        clock_gettime(CLOCK_MONOTONIC, &t);
        now = t.tv_sec * 1000 + t.tv_nsec / 1000000;
        if (now >= next) {
            /* UPDATE: new readings, compared with the last ones */
            memcpy(cpu_prev, cpu_now, sizeof cpu_now);
            read_cpus();
            read_procs();
            memmove(hist, hist + 1, sizeof hist[0] * (HIST - 1));
            hist[HIST - 1] = cpu_percent(0);
            next = now + 1000;
        }
        /* DRAW */
        draw();
    }
    return 0;
}
