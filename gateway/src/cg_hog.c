/*
 * cg-hog - CPU load for the CanalGuard stress tests on QNX 8.0.
 *
 * Starts one busy thread per CPU at SCHED_FIFO priority -p (default 15), each
 * pinned to its own CPU, for -t seconds (default 30), then exits by itself.
 * While it runs, every thread below that priority gets no CPU time at all
 * (shells and sshd at 10 freeze), so the main thread waits at priority 60 to
 * be able to stop the load.
 *
 * It refuses to run at or above the priority of io-sock, the network stack:
 * then incoming packets couldn't be processed at all, and no priority inside
 * the gateway could help.
 *
 *   cg-hog [-p priority] [-t seconds]
 */
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/neutrino.h>
#include <sys/syspage.h>
#include <unistd.h>

#define MAX_CPUS     32
#define MAIN_PRIO    60

static atomic_int g_stop;

/* Highest current priority among io-sock's threads, from pidin; -1 if not found. */
static int iosock_priority(void)
{
    FILE *p = popen("pidin -p io-sock 2>/dev/null", "r");
    if (!p)
        return -1;
    char line[256];
    int prio = -1;
    while (fgets(line, sizeof line, p)) {
        char pid[32], tid[32], name[160], pr[32];
        if (sscanf(line, "%31s %31s %159s %31s", pid, tid, name, pr) == 4 && strstr(name, "io-sock")) {
            int v = atoi(pr);
            if (v > prio)
                prio = v;
        }
    }
    pclose(p);
    return prio;
}

static void *hog(void *arg)
{
    unsigned cpu = (unsigned)(uintptr_t)arg;
    ThreadCtl(_NTO_TCTL_RUNMASK, (void *)(uintptr_t)(1u << cpu));
    volatile uint64_t n = 0;
    while (!atomic_load_explicit(&g_stop, memory_order_relaxed))
        n++;
    return NULL;
}

int main(int argc, char **argv)
{
    int prio = 15, secs = 30, opt;
    while ((opt = getopt(argc, argv, "p:t:")) != -1) {
        switch (opt) {
        case 'p': prio = atoi(optarg); break;
        case 't': secs = atoi(optarg); break;
        default:
            fprintf(stderr, "usage: %s [-p priority] [-t seconds]\n", argv[0]);
            return 2;
        }
    }
    if (secs < 1 || secs > 120 || prio < 1 || prio >= MAIN_PRIO) {
        fprintf(stderr, "cg-hog: need 1-120 s and a priority below %d\n", MAIN_PRIO);
        return 2;
    }
    int io = iosock_priority();
    if (io < 0) {
        fprintf(stderr, "cg-hog: can't read io-sock's priority, refusing to run\n");
        return 1;
    }
    if (prio >= io) {
        fprintf(stderr, "cg-hog: priority %d is not below io-sock's %d, refusing to run\n", prio, io);
        return 1;
    }

    int ncpu = _syspage_ptr->num_cpu;
    if (ncpu > MAX_CPUS)
        ncpu = MAX_CPUS;

    /* The main thread must outrank the busy threads, or it could never stop them. */
    struct sched_param sp;
    memset(&sp, 0, sizeof sp);
    sp.sched_priority = MAIN_PRIO;
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);

    printf("cg-hog: %d busy threads at SCHED_FIFO %d for %d s (io-sock at %d)\n", ncpu, prio, secs, io);
    fflush(stdout);

    pthread_t t[MAX_CPUS];
    int started = 0;
    for (int i = 0; i < ncpu; i++) {
        pthread_attr_t a;
        struct sched_param hp;
        memset(&hp, 0, sizeof hp);
        hp.sched_priority = prio;
        pthread_attr_init(&a);
        pthread_attr_setinheritsched(&a, PTHREAD_EXPLICIT_SCHED);
        pthread_attr_setschedpolicy(&a, SCHED_FIFO);
        pthread_attr_setschedparam(&a, &hp);
        int rc = pthread_create(&t[i], &a, hog, (void *)(uintptr_t)i);
        pthread_attr_destroy(&a);
        if (rc != 0) {
            fprintf(stderr, "cg-hog: pthread_create: %s\n", strerror(rc));
            break;
        }
        started++;
    }
    sleep((unsigned)secs);
    atomic_store(&g_stop, 1);
    for (int i = 0; i < started; i++)
        pthread_join(t[i], NULL);
    printf("cg-hog: stopped after %d s\n", secs);
    return started == ncpu ? 0 : 1;
}
