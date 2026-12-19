/* sharunner-checker <session> <problems-dir> <sha-compare>
 *
 * IO thread (main): all FIFO and GUI traffic. Dispatcher thread: waits on pending_tests, takes
 * SIGUSR1 and SIGINT, and starts one detached comparator per queued test. Each comparator runs
 * sha-compare in a child. */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "inventory.h"

#define SEND_DEADLINE_MS 5000

static const char *compare_path;
static char session[IPC_TOKEN_LEN + 1];

/* results[] and verdicts live in the engine; `lock` guards it and the state below. */
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static sem_t pending_tests; /* one post per queued comparison */
static engine *results;
static int active_cmp;
static int stopping;       /* start no more comparisons */
static int quit;           /* dispatcher may exit */
static int stop_requested; /* SIGINT seen */
static int status_due;     /* SIGUSR1 seen; the counts below are the answer */
static uint32_t status_pending, status_active;
static int wake[2]; /* comparator and dispatcher -> IO thread */

/* Only the dispatcher thread has these unblocked, so only it runs the handler. */
static sigset_t handled;
static volatile sig_atomic_t got_usr1, got_int;

static void on_signal(int signo) {
    int saved = errno;
    if (signo == SIGUSR1) got_usr1 = 1;
    else got_int = 1;
    sem_post(&pending_tests); /* async-signal-safe: wakes the dispatcher */
    errno = saved;
}

/* IO thread only */
static ipc_writer to_runner, to_contest, to_gui;
static ipc_writer *const writers[] = {&to_runner, &to_contest, &to_gui};
static int broken;

static void wake_io(void) {
    ssize_t ignored = write(wake[1], "x", 1); /* a full pipe already wakes the reader */
    (void)ignored;
}

/* AC or WA only from a clean exit with an exact report; everything else is IE. */
static int run_compare(const engine_job *job, uint32_t *line) {
    char expected[256], report[64];
    size_t used = 0, digits;
    ssize_t n;
    int p[2], status;
    pid_t child;

    snprintf(expected, sizeof expected, SHARUNNER_ROOT "/tests/%s/%u.out", job->key,
             (unsigned)job->test);
    if (pipe2(p, O_CLOEXEC) != 0) return IPC_IE;
    child = fork();
    if (child == 0) { /* only async-signal-safe calls between fork and exec */
        /* A Ctrl+C sent to the whole process group must not kill a comparison and turn it into
         * IE. Ignored survives exec, even in a program that resets its signal mask. */
        signal(SIGINT, SIG_IGN);
        signal(SIGUSR1, SIG_IGN);
        if (dup2(p[1], STDOUT_FILENO) >= 0)
            execl(compare_path, "sha-compare", expected, job->actual, job->trim ? "trim" : "exact",
                  (char *)0);
        _exit(127);
    }
    close(p[1]);
    while (child > 0 && used < sizeof report - 1) {
        n = read(p[0], report + used, sizeof report - 1 - used);
        if (n > 0) used += (size_t)n;
        else if (n == 0 || errno != EINTR) break;
    }
    close(p[0]);
    if (child < 0) return IPC_IE;
    while (waitpid(child, &status, 0) < 0)
        if (errno != EINTR) return IPC_IE;
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) return IPC_IE;
    report[used] = '\0';
    if (strcmp(report, "AC\n") == 0) return IPC_AC;
    if (strncmp(report, "WA line=", 8) != 0) return IPC_IE;
    digits = strspn(report + 8, "0123456789");
    if (!digits || strcmp(report + 8 + digits, "\n") != 0) return IPC_IE;
    *line = (uint32_t)strtoul(report + 8, 0, 10);
    return IPC_WA;
}

/* Lock held. */
static void finish_compare(const engine_job *job, int verdict, uint32_t line) {
    engine_compare_done(results, job->id, verdict, line);
    active_cmp--;
    wake_io();
}

static void *comparator(void *arg) {
    uint32_t line = 0;
    int verdict = run_compare(arg, &line);
    pthread_mutex_lock(&lock);
    finish_compare(arg, verdict, line);
    pthread_mutex_unlock(&lock); /* nothing shared is touched after this */
    free(arg);
    return 0;
}

static void *dispatcher(void *unused) {
    pthread_attr_t detached;
    (void)unused;
    pthread_attr_init(&detached);
    pthread_attr_setdetachstate(&detached, PTHREAD_CREATE_DETACHED);
    pthread_sigmask(SIG_UNBLOCK, &handled, 0);
    for (;;) {
        static engine_job next; /* taken here first, so a failed copy still gets a verdict */
        engine_job *job;
        pthread_t thread;
        int got;
        while (sem_wait(&pending_tests) != 0 && errno == EINTR) {}
        pthread_mutex_lock(&lock);
        if (got_usr1) {
            got_usr1 = 0;
            status_pending = (uint32_t)engine_queued(results);
            status_active = (uint32_t)active_cmp;
            status_due = 1;
            wake_io();
        }
        if (got_int) {
            got_int = 0;
            stop_requested = stopping = 1;
            wake_io();
        }
        if (quit) {
            pthread_mutex_unlock(&lock);
            break;
        }
        got = !stopping && engine_next_job(results, &next);
        if (got) active_cmp++; /* before the thread exists, so shutdown cannot miss it */
        pthread_mutex_unlock(&lock);
        if (!got) continue;
        job = malloc(sizeof *job);
        if (job) *job = next;
        /* The comparator inherits this mask, so the handler only ever runs here. */
        pthread_sigmask(SIG_BLOCK, &handled, 0);
        got = job && pthread_create(&thread, &detached, comparator, job) == 0;
        pthread_sigmask(SIG_UNBLOCK, &handled, 0);
        if (!got) {
            pthread_mutex_lock(&lock);
            finish_compare(job ? job : &next, IPC_IE, 0);
            pthread_mutex_unlock(&lock);
        }
    }
    pthread_attr_destroy(&detached);
    return 0;
}

static void flush(ipc_writer *w) {
    ipc_err e = ipc_writer_flush(w);
    if (e != IPC_OK && e != IPC_ERR_AGAIN) broken = 1;
}

static void send_msg(const ipc_msg *m, int gui_copy) {
    static char frame[IPC_MAX_FRAME + 1];
    int judged = m->op == IPC_VERDICT && !gui_copy;
    ipc_writer *w = m->op == IPC_RUN ? &to_runner : judged ? &to_contest : &to_gui;
    ipc_channel ch = m->op == IPC_RUN ? IPC_CHECKER_TO_RUNNER
                   : judged ? IPC_CHECKER_TO_CONTEST : IPC_CHECKER_TO_GUI;
    size_t len;
    if (ipc_format(ch, m, frame, sizeof frame, &len) != IPC_OK ||
        ipc_writer_push(w, frame, len, SEND_DEADLINE_MS) != IPC_OK) {
        broken = 1;
        return;
    }
    flush(w);
}

/* Moves engine output to the writers; returns 0 if the engine still holds what does not fit. */
static int send_results(int no_new_runs) {
    static ipc_msg m;
    size_t i;
    for (;;) {
        int got;
        for (i = 0; i < 3; i++)
            if (writers[i]->count == IPC_QUEUE_DEPTH) return 0;
        pthread_mutex_lock(&lock);
        got = engine_pop(results, &m);
        pthread_mutex_unlock(&lock);
        if (!got) return 1;
        if (!(no_new_runs && m.op == IPC_RUN)) send_msg(&m, got == ENGINE_TO_GUI);
    }
}

static void on_line(void *ctx, ipc_err err, const char *line, size_t len) {
    static ipc_msg m;
    ipc_channel ch = *(const ipc_channel *)ctx;
    int queued = 0;
    if (err == IPC_OK) err = ipc_parse(ch, line, len, &m);
    if (err != IPC_OK) {
        fprintf(stderr, "checker: dropped bad frame (error %d)\n", (int)err);
        return;
    }
    pthread_mutex_lock(&lock);
    if (ch == IPC_RUNNER_TO_CHECKER)
        queued = engine_frame(results, &m);
    else if (m.op == IPC_SERVICE_DOWN && m.role == IPC_ROLE_RUNNER && strcmp(m.session, session) == 0) {
        if (!stop_requested) engine_runner_down(results); /* in a shutdown its exit is expected */
    }
    else if (m.op == IPC_CANCEL)
        engine_cancel(results, m.id, m.request);
    pthread_mutex_unlock(&lock);
    if (queued) sem_post(&pending_tests);
}

/* READY, STOPPED and QUEUE_STATUS */
static void send_status(ipc_op op, uint32_t pending, uint32_t active) {
    static ipc_msg m;
    m.op = op;
    m.pending = pending;
    m.active = active;
    strcpy(m.session, session);
    send_msg(&m, 0);
}

static int open_fifo(const char *name, int *fd) {
    char path[128];
    snprintf(path, sizeof path, SHARUNNER_ROOT "/%s.fifo", name);
    if (ipc_fifo_open(path, fd) == IPC_OK) return 0;
    fprintf(stderr, "checker: cannot open %s\n", path);
    return -1;
}

int main(int argc, char **argv) {
    static ipc_framer from_runner, from_gui;
    ipc_channel runner_ch = IPC_RUNNER_TO_CHECKER, gui_ch = IPC_GUI_TO_CHECKER;
    inventory *tests;
    pthread_t dispatch;
    int in_fd, run_fd, verdict_fd, stop = 0, stopped_sent = 0, gui_closed = 0;
    struct sigaction action;
    size_t i;

    if (argc != 4 || strlen(argv[1]) != IPC_TOKEN_LEN ||
        strspn(argv[1], "0123456789abcdef") != IPC_TOKEN_LEN) {
        fprintf(stderr, "usage: sharunner-checker <session> <problems-dir> <sha-compare>\n");
        return 2;
    }
    strcpy(session, argv[1]);
    compare_path = argv[3];
    signal(SIGPIPE, SIG_IGN); /* a dead GUI must not kill the drain */
    sigemptyset(&handled);
    sigaddset(&handled, SIGINT);
    sigaddset(&handled, SIGUSR1);
    pthread_sigmask(SIG_BLOCK, &handled, 0); /* before any thread exists */
    memset(&action, 0, sizeof action);
    action.sa_handler = on_signal;
    action.sa_mask = handled;
    action.sa_flags = SA_RESTART;

    if (open_fifo("runner_to_checker", &in_fd) || open_fifo("checker_to_runner", &run_fd) ||
        open_fifo("checker_to_contest", &verdict_fd) || !(tests = inventory_publish(argv[2])) ||
        !(results = engine_new(inventory_lookup, tests)) || pipe2(wake, O_NONBLOCK | O_CLOEXEC) ||
        sem_init(&pending_tests, 0, 0) || sigaction(SIGINT, &action, 0) ||
        sigaction(SIGUSR1, &action, 0) || pthread_create(&dispatch, 0, dispatcher, 0))
        return 1;
    ipc_writer_init(&to_runner, run_fd, ipc_write, ipc_now_ms);
    ipc_writer_init(&to_contest, verdict_fd, ipc_write, ipc_now_ms);
    ipc_writer_init(&to_gui, STDOUT_FILENO, ipc_write, ipc_now_ms);
    ipc_framer_init(&from_runner);
    ipc_framer_init(&from_gui);
    send_status(IPC_READY, 0, 0);

    for (;;) {
        struct pollfd fds[6] = {{in_fd, POLLIN, 0}, {STDIN_FILENO, POLLIN, 0}, {wake[0], POLLIN, 0}};
        int timeout = -1, idle, drained, due, pending = 0;
        uint32_t queued, active;
        char drain[64];

        pthread_mutex_lock(&lock);
        if (broken || stop_requested) stop = 1;
        if (stop) stopping = 1; /* comparators already running still finish */
        idle = active_cmp == 0;
        due = status_due;
        queued = status_pending;
        active = status_active;
        if (due && to_gui.count < IPC_QUEUE_DEPTH) status_due = 0;
        pthread_mutex_unlock(&lock);
        if (due && to_gui.count < IPC_QUEUE_DEPTH && !stopped_sent) {
            send_status(IPC_QUEUE_STATUS, queued, active);
            due = 0;
        }
        /* idle was read first: whatever the last comparator produced is visible here */
        drained = send_results(stop);
        if (stop && idle && drained && !due && !stopped_sent && to_gui.count < IPC_QUEUE_DEPTH) {
            send_status(IPC_STOPPED, 0, 0);
            stopped_sent = 1;
        }
        for (i = 0; i < 3; i++) {
            int t = ipc_writer_timeout_ms(writers[i]);
            fds[3 + i].fd = t < 0 ? -1 : ipc_writer_fd(writers[i]);
            fds[3 + i].events = POLLOUT;
            fds[3 + i].revents = 0;
            if (t < 0) continue;
            pending = 1;
            if (timeout < 0 || t < timeout) timeout = t;
        }
        if (stopped_sent && !pending) break;
        if (stop) fds[0].fd = -1; /* the GUI is still heard: it may cancel while we drain */
        if (gui_closed || stopped_sent) fds[1].fd = -1; /* STOPPED is the last word */

        if (poll(fds, 6, timeout) < 0 && errno != EINTR) return 1;
        if (fds[0].revents) {
            ipc_err e = ipc_read(in_fd, &from_runner, on_line, &runner_ch);
            if (e == IPC_ERR_IO || e == IPC_ERR_EOF) broken = 1;
        }
        if (fds[1].revents) { /* the GUI closing stdin asks us to stop */
            ipc_err e = ipc_read(STDIN_FILENO, &from_gui, on_line, &gui_ch);
            if (e == IPC_ERR_EOF || e == IPC_ERR_IO) stop = gui_closed = 1;
        }
        if (fds[2].revents)
            while (read(wake[0], drain, sizeof drain) > 0) {}
        for (i = 0; i < 3; i++)
            if (ipc_writer_pending(writers[i])) flush(writers[i]);
    }
    pthread_mutex_lock(&lock);
    quit = 1;
    pthread_mutex_unlock(&lock);
    sem_post(&pending_tests);
    pthread_join(dispatch, 0);
    return broken;
}
