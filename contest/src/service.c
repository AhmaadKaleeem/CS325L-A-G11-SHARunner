/* sharunner-contest <session> <sha-score> [--duration-ms MS] [--tl-ms MS] [--ml-kb KB] [--save-path PATH]
 *
 * Lock order (G11-S-M5):
 *   1. Acquire `board_lock` only to read or update submissions[], committed_history[],
 *      pending_queue[], standings_lines[], or gui_outbox[].
 *   2. Never hold `board_lock` while writing to a FIFO or pipe, reading from sha-score,
 *      staging files, or calling waitpid().
 *   3. `board_pending` semaphore may be posted with or without `board_lock`.
 */
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "sharunner/ipc.h"

#define ROOT "/tmp/sharunner"
#define SEND_DEADLINE_MS 5000
#define RUNNER_DOWN_GRACE_MS 1500
#define SCORER_REPLY_MS 1000
#define SCORER_EXIT_MS 200

typedef enum {
    SUB_RECEIVED = 0,
    SUB_LATE,
    SUB_QUEUED,
    SUB_RUNNING,
    SUB_JUDGED,
    SUB_CANCELLED,
    SUB_INTERRUPTED
} sub_state;

typedef struct {
    char id[IPC_TOKEN_LEN + 1];
    char team[IPC_KEY_LEN + 1];
    char problem[IPC_KEY_LEN + 1];
    int lang;
    sub_state state;
    int verdict;
    uint32_t passed;
    uint32_t total;
    uint64_t submit_elapsed_ms;
} submission_rec;

typedef struct {
    char id[IPC_TOKEN_LEN + 1];
    char problem[IPC_KEY_LEN + 1];
    char team[IPC_KEY_LEN + 1];
    char verdict[8];
    uint64_t elapsed_ms;
} score_event;

static char session[IPC_TOKEN_LEN + 1];
static const char *score_exe;
static const char *save_path = ROOT "/standings.txt";
static uint64_t duration_ms = 3600000ULL;
static uint32_t default_tl_ms = 2000;
static uint32_t default_ml_kb = 262144;

static int fd_c2r = -1;
static int fd_c2c = -1;
static int wake[2] = {-1, -1};

/* Signal flags: handlers only set flags and write one byte to wake[1]. */
static sigset_t handled_sigs;
static volatile sig_atomic_t got_alrm;
static volatile sig_atomic_t got_int;

static void on_sigalrm(int signo)
{
    int saved = errno;
    (void)signo;
    got_alrm = 1;
    ssize_t ignored = write(wake[1], "a", 1);
    (void)ignored;
    errno = saved;
}

static void on_sigint(int signo)
{
    int saved = errno;
    (void)signo;
    got_int = 1;
    ssize_t ignored = write(wake[1], "i", 1);
    (void)ignored;
    errno = saved;
}

static uint64_t mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000ULL);
}

static int64_t clock_ms(void)
{
    return (int64_t)mono_ms();
}

/* Shared state guarded by `board_lock`. */
static pthread_mutex_t board_lock = PTHREAD_MUTEX_INITIALIZER;
static sem_t board_pending;

static submission_rec *submissions;
static size_t nsubs, cap_subs;

static score_event *pending_queue;
static size_t npending, cap_pending;

static score_event *committed_history;
static size_t nhistory, cap_history;

static char **standings_lines;
static size_t nstandings;

static char **gui_outbox;
static size_t noutbox, cap_outbox;

static int stopping;
static int contest_started;
static uint64_t contest_start_ms;
static uint64_t next_id_seq = 1;

static void wake_io(void)
{
    ssize_t ignored = write(wake[1], "w", 1);
    (void)ignored;
}

/* Must be called with `board_lock` held. */
static void queue_gui_line_locked(const char *line)
{
    if (noutbox == cap_outbox) {
        size_t ncap = cap_outbox ? cap_outbox * 2 : 32;
        char **p = realloc(gui_outbox, ncap * sizeof(*p));
        if (!p)
            return;
        gui_outbox = p;
        cap_outbox = ncap;
    }
    char *copy = strdup(line);
    if (copy)
        gui_outbox[noutbox++] = copy;
}

static void free_lines(char **lines, size_t n)
{
    for (size_t i = 0; i < n; i++)
        free(lines[i]);
    free(lines);
}

static const char *lang_str(int lang)
{
    switch (lang) {
    case IPC_LANG_C: return "c";
    case IPC_LANG_CPP: return "cpp";
    case IPC_LANG_PYTHON: return "python";
    default: return "cpp";
    }
}

static const char *verdict_str(int v)
{
    switch (v) {
    case IPC_AC: return "AC";
    case IPC_WA: return "WA";
    case IPC_TLE: return "TLE";
    case IPC_MLE: return "MLE";
    case IPC_RE: return "RE";
    case IPC_CE: return "CE";
    default: return "IE";
    }
}

static const char *state_str(sub_state st)
{
    switch (st) {
    case SUB_RECEIVED: return "Received";
    case SUB_LATE: return "Late";
    case SUB_QUEUED: return "Queued";
    case SUB_RUNNING: return "Running";
    case SUB_JUDGED: return "Judged";
    case SUB_CANCELLED: return "Cancelled";
    case SUB_INTERRUPTED: return "Interrupted";
    default: return "Unknown";
    }
}

static void format_sub_status(const submission_rec *s, char *buf, size_t cap)
{
    const char *v = (s->state == SUB_JUDGED) ? verdict_str(s->verdict) : "-";
    snprintf(buf, cap, "SUB_STATUS|%s|%s|%s|%s|%s|%s|%u/%u\n",
             s->id, s->team, s->problem, lang_str(s->lang),
             state_str(s->state), v, s->passed, s->total);
}

/* Must be called with `board_lock` held. */
static submission_rec *find_sub_locked(const char *id)
{
    for (size_t i = 0; i < nsubs; i++) {
        if (strcmp(submissions[i].id, id) == 0)
            return &submissions[i];
    }
    return NULL;
}

/* Must be called with `board_lock` held. */
static submission_rec *add_sub_locked(const char *id, const char *team,
                                      const char *problem, int lang,
                                      sub_state state, uint64_t elapsed_ms)
{
    if (nsubs == cap_subs) {
        size_t ncap = cap_subs ? cap_subs * 2 : 64;
        submission_rec *p = realloc(submissions, ncap * sizeof(*p));
        if (!p)
            return NULL;
        submissions = p;
        cap_subs = ncap;
    }
    submission_rec *s = &submissions[nsubs++];
    memset(s, 0, sizeof(*s));
    snprintf(s->id, sizeof(s->id), "%s", id);
    snprintf(s->team, sizeof(s->team), "%s", team);
    snprintf(s->problem, sizeof(s->problem), "%s", problem);
    s->lang = lang;
    s->state = state;
    s->submit_elapsed_ms = elapsed_ms;
    return s;
}

/* Must be called with `board_lock` held. */
static void enqueue_verdict_locked(const submission_rec *s, int verdict)
{
    if (npending == cap_pending) {
        size_t ncap = cap_pending ? cap_pending * 2 : 32;
        score_event *p = realloc(pending_queue, ncap * sizeof(*p));
        if (!p)
            return;
        pending_queue = p;
        cap_pending = ncap;
    }
    score_event *ev = &pending_queue[npending++];
    memset(ev, 0, sizeof(*ev));
    snprintf(ev->id, sizeof(ev->id), "%s", s->id);
    snprintf(ev->problem, sizeof(ev->problem), "%s", s->problem);
    snprintf(ev->team, sizeof(ev->team), "%s", s->team);
    snprintf(ev->verdict, sizeof(ev->verdict), "%s", verdict_str(verdict));
    ev->elapsed_ms = s->submit_elapsed_ms;
    sem_post(&board_pending);
}

static void mint_id(char out[IPC_TOKEN_LEN + 1])
{
    uint64_t seq = next_id_seq++;
    uint64_t t = mono_ms();
    snprintf(out, IPC_TOKEN_LEN + 1, "%08x%08x%016" PRIx64,
             (unsigned)getpid(), (unsigned)(t & 0xffffffffU), seq);
}

static int stage_submission(const char *id, const char *problem,
                            const char *source_path, char *staged_src, size_t cap)
{
    char stage_dir[256];
    char manifest_path[300];
    struct stat st;

    if (mkdir(ROOT "/stage", 0755) != 0 && errno != EEXIST)
        return -1;
    snprintf(stage_dir, sizeof(stage_dir), ROOT "/stage/%s", id);
    if (mkdir(stage_dir, 0755) != 0 && errno != EEXIST)
        return -1;

    int in_fd = open(source_path, O_RDONLY);
    if (in_fd < 0)
        return -1;
    if (fstat(in_fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(in_fd);
        return -1;
    }

    if (snprintf(staged_src, cap, "%s/source", stage_dir) >= (int)cap) {
        close(in_fd);
        return -1;
    }
    int out_fd = open(staged_src, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (out_fd < 0) {
        close(in_fd);
        return -1;
    }

    char buf[8192];
    ssize_t nr;
    while ((nr = read(in_fd, buf, sizeof(buf))) > 0) {
        ssize_t off = 0;
        while (off < nr) {
            ssize_t nw = write(out_fd, buf + off, (size_t)(nr - off));
            if (nw < 0) {
                if (errno == EINTR)
                    continue;
                close(in_fd);
                close(out_fd);
                return -1;
            }
            off += nw;
        }
    }
    close(in_fd);
    close(out_fd);
    if (nr < 0)
        return -1;

    snprintf(manifest_path, sizeof(manifest_path), "%s/manifest", stage_dir);
    int mfd = open(manifest_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (mfd < 0)
        return -1;
    char mline[IPC_KEY_LEN + 2];
    int mlen = snprintf(mline, sizeof(mline), "%s\n", problem);
    ssize_t mw = write(mfd, mline, (size_t)mlen);
    close(mfd);
    return (mw == mlen) ? 0 : -1;
}

/* Both worker threads have joined before publishing the final standings. */
static int save_standings_file(void)
{
    if (!save_path || save_path[0] == '\0')
        return 0;

    char *temporary = NULL;
    if (asprintf(&temporary, "%s.XXXXXX", save_path) < 0) return -1;
    const int fd = mkstemp(temporary);
    if (fd < 0) {
        free(temporary);
        return -1;
    }
    FILE *file = fdopen(fd, "w");
    int ok = file != NULL;
    if (file) {
        for (size_t i = 0; i < nstandings && ok; i++)
            ok = fprintf(file, "%s\n", standings_lines[i]) >= 0;
        if (fclose(file) != 0) ok = 0;
    } else {
        close(fd);
    }
    if (ok) ok = rename(temporary, save_path) == 0;
    if (!ok) unlink(temporary);
    free(temporary);
    return ok ? 0 : -1;
}

/* ---- Scorer process management (owned exclusively by standings_thread) ---- */

typedef struct {
    pid_t pid;
    int in_fd;
    int out_fd;
} scorer_proc;

static int start_scorer(scorer_proc *sc)
{
    int p_in[2], p_out[2];
    if (pipe2(p_in, O_CLOEXEC) != 0)
        return -1;
    if (pipe2(p_out, O_CLOEXEC) != 0) {
        close(p_in[0]);
        close(p_in[1]);
        return -1;
    }

    pid_t pid = fork();
    if (pid < 0) {
        close(p_in[0]);
        close(p_in[1]);
        close(p_out[0]);
        close(p_out[1]);
        return -1;
    }
    if (pid == 0) {
        /* Async-signal-safe only between fork and exec. */
        signal(SIGINT, SIG_IGN);
        signal(SIGALRM, SIG_IGN);
        if (dup2(p_in[0], STDIN_FILENO) >= 0 && dup2(p_out[1], STDOUT_FILENO) >= 0) {
            execl(score_exe, "sha-score", (char *)NULL);
        }
        _exit(127);
    }

    close(p_in[0]);
    close(p_out[1]);
    sc->pid = pid;
    sc->in_fd = p_in[1];
    sc->out_fd = p_out[0];
    return 0;
}

static void stop_scorer(scorer_proc *sc, int graceful)
{
    if (sc->pid <= 0)
        return;
    if (sc->in_fd >= 0) {
        close(sc->in_fd);
        sc->in_fd = -1;
    }
    if (sc->out_fd >= 0) {
        close(sc->out_fd);
        sc->out_fd = -1;
    }
    /* Closing stdin asks the helper to exit. A stopped helper needs SIGKILL. */
    uint64_t deadline = mono_ms() + (graceful ? SCORER_EXIT_MS : 0);
    pid_t waited;
    do {
        waited = waitpid(sc->pid, NULL, WNOHANG);
        if (waited == 0 && mono_ms() < deadline) poll(NULL, 0, 5);
    } while ((waited == 0 || (waited < 0 && errno == EINTR)) && mono_ms() < deadline);
    if (waited == 0 || (waited < 0 && errno == EINTR)) {
        kill(sc->pid, SIGKILL);
        while (waitpid(sc->pid, NULL, 0) < 0 && errno == EINTR) {}
    }
    sc->pid = -1;
}

static int wait_for_reply(int fd, uint64_t deadline)
{
    struct pollfd ready = {.fd = fd, .events = POLLIN};
    for (;;) {
        uint64_t now = mono_ms();
        if (now >= deadline) return -1;
        int rc = poll(&ready, 1, (int)(deadline - now));
        if (rc < 0 && errno == EINTR) continue;
        return rc > 0 && (ready.revents & POLLIN) ? 0 : -1;
    }
}

static int read_line_fd(int fd, char *buf, size_t cap, char *carry,
                        size_t *carry_len, uint64_t deadline)
{
    for (;;) {
        for (size_t i = 0; i < *carry_len; i++) {
            if (carry[i] == '\n') {
                size_t len = (i < cap - 1) ? i : (cap - 1);
                memcpy(buf, carry, len);
                buf[len] = '\0';
                size_t rem = *carry_len - (i + 1);
                if (rem > 0)
                    memmove(carry, carry + i + 1, rem);
                *carry_len = rem;
                return 1;
            }
        }
        if (*carry_len >= cap - 1 || wait_for_reply(fd, deadline) != 0)
            return -1;
        ssize_t n = read(fd, carry + *carry_len, cap - 1 - *carry_len);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (n == 0)
            return 0;
        *carry_len += (size_t)n;
    }
}

static int apply_scorer_event(scorer_proc *sc, const score_event *ev,
                              char ***out_rows, size_t *out_nrows)
{
    char req[512];
    int rlen = snprintf(req, sizeof(req), "SCORE|%s|%s|%s|%s|%" PRIu64 "\n",
                        ev->id, ev->problem, ev->team, ev->verdict, ev->elapsed_ms);
    if (rlen <= 0 || (size_t)rlen >= sizeof(req))
        return -1;
    if (ipc_write(sc->in_fd, req, (size_t)rlen) != rlen)
        return -1;

    char carry[4096];
    size_t carry_len = 0;
    char line[4096];
    char **rows = NULL;
    size_t nrows = 0;

    uint64_t deadline = mono_ms() + SCORER_REPLY_MS;
    for (;;) {
        int rc = read_line_fd(sc->out_fd, line, sizeof(line), carry, &carry_len, deadline);
        if (rc <= 0) {
            free_lines(rows, nrows);
            return -1;
        }
        if (strncmp(line, "ROW|", 4) == 0) {
            char **p = realloc(rows, (nrows + 1) * sizeof(*p));
            if (p) {
                rows = p;
                rows[nrows++] = strdup(line + 4);
            }
        } else if (strncmp(line, "DONE|", 5) == 0) {
            *out_rows = rows;
            *out_nrows = nrows;
            return 0;
        } else if (strncmp(line, "ERR|", 4) == 0) {
            free_lines(rows, nrows);
            return -1;
        }
    }
}

static int replay_history(scorer_proc *sc, const score_event *hist, size_t n,
                          char ***out_rows, size_t *out_nrows)
{
    char **rows = NULL;
    size_t nrows = 0;
    for (size_t i = 0; i < n; i++) {
        free_lines(rows, nrows);
        rows = NULL;
        nrows = 0;
        if (apply_scorer_event(sc, &hist[i], &rows, &nrows) != 0)
            return -1;
    }
    *out_rows = rows;
    *out_nrows = nrows;
    return 0;
}

static int scoring_ok;

static void *standings_worker(void *arg)
{
    (void)arg;
    scorer_proc sc = {.pid = -1, .in_fd = -1, .out_fd = -1};
    scoring_ok = start_scorer(&sc) == 0;

    for (;;) {
        while (sem_wait(&board_pending) != 0 && errno == EINTR) {}

        pthread_mutex_lock(&board_lock);
        if (npending == 0) {
            int done = stopping;
            pthread_mutex_unlock(&board_lock);
            if (done)
                break;
            continue;
        }

        score_event ev = pending_queue[0];
        if (npending > 1)
            memmove(&pending_queue[0], &pending_queue[1], (npending - 1) * sizeof(pending_queue[0]));
        npending--;

        if (nhistory == cap_history) {
            size_t ncap = cap_history ? cap_history * 2 : 64;
            score_event *p = realloc(committed_history, ncap * sizeof(*p));
            if (p) {
                committed_history = p;
                cap_history = ncap;
            }
        }
        if (nhistory < cap_history)
            committed_history[nhistory++] = ev;

        /* Snapshot history for replay in case sha-score dies before/during this event. */
        size_t hist_len = nhistory;
        score_event *hist_copy = malloc(hist_len * sizeof(*hist_copy));
        if (hist_copy)
            memcpy(hist_copy, committed_history, hist_len * sizeof(*hist_copy));
        pthread_mutex_unlock(&board_lock);

        char **rows = NULL;
        size_t nrows = 0;
        int updated = sc.pid > 0 && apply_scorer_event(&sc, &ev, &rows, &nrows) == 0;
        if (!updated) {
            stop_scorer(&sc, 0);
            if (start_scorer(&sc) == 0 && hist_copy) {
                updated = replay_history(&sc, hist_copy, hist_len, &rows, &nrows) == 0;
            }
            if (!updated) stop_scorer(&sc, 0);
        }
        free(hist_copy);
        scoring_ok = updated;

        if (updated) {
            pthread_mutex_lock(&board_lock);
            free_lines(standings_lines, nstandings);
            standings_lines = rows;
            nstandings = nrows;
            for (size_t i = 0; i < nrows; i++) {
                char msg[4096];
                snprintf(msg, sizeof(msg), "SCORE_ROW|%s\n", rows[i] ? rows[i] : "");
                queue_gui_line_locked(msg);
            }
            char end_msg[64];
            snprintf(end_msg, sizeof(end_msg), "SCORE_END|%zu\n", nrows);
            queue_gui_line_locked(end_msg);
            pthread_mutex_unlock(&board_lock);
            wake_io();
        }
    }

    stop_scorer(&sc, 1);
    return NULL;
}

/* ---- Intake / IO thread ---- */

typedef struct {
    ipc_writer to_runner;
    ipc_writer to_gui;
    char **notifications;
    size_t notifications_size, notifications_sent;
    int judge_unavailable;
    int runner_down;
    uint64_t runner_down_deadline_ms;
    int done;
} io_ctx;

static void flush_notifications(io_ctx *io)
{
    if (!io->notifications) {
        pthread_mutex_lock(&board_lock);
        io->notifications = gui_outbox;
        io->notifications_size = noutbox;
        gui_outbox = NULL;
        noutbox = 0;
        cap_outbox = 0;
        pthread_mutex_unlock(&board_lock);
    }

    while (io->notifications_sent < io->notifications_size && io->to_gui.count < IPC_QUEUE_DEPTH) {
        const char *line = io->notifications[io->notifications_sent];
        if (line && ipc_writer_push(&io->to_gui, line, strlen(line), SEND_DEADLINE_MS) != IPC_OK)
            break;
        io->notifications_sent++;
    }
    if (io->notifications_sent == io->notifications_size) {
        free_lines(io->notifications, io->notifications_size);
        io->notifications = NULL;
        io->notifications_sent = io->notifications_size = 0;
    }
}

typedef struct {
    ipc_framer framer;
    char chunk[4096];
    size_t offset, size;
    size_t runner_slots, gui_slots;
} input_stream;

static int room_for_input(const io_ctx *io, const input_stream *input)
{
    return io->to_runner.count <= IPC_QUEUE_DEPTH - input->runner_slots &&
           io->to_gui.count <= IPC_QUEUE_DEPTH - input->gui_slots;
}

static void feed_pending(input_stream *input, ipc_line_fn callback, io_ctx *io)
{
    while (input->offset < input->size && room_for_input(io, input)) {
        ipc_framer_feed(&input->framer, input->chunk + input->offset, 1, callback, io);
        input->offset++;
    }
}

static int receive_chunk(input_stream *input, int fd)
{
    ssize_t n = read(fd, input->chunk, sizeof input->chunk);
    if (n <= 0) return n < 0 && (errno == EAGAIN || errno == EINTR);
    input->offset = 0;
    input->size = (size_t)n;
    return 1;
}

static void send_gui_now(io_ctx *io, const char *frame)
{
    ipc_writer_push(&io->to_gui, frame, strlen(frame), SEND_DEADLINE_MS);
}

static void on_gui_line(void *ctx, ipc_err err, const char *line, size_t len)
{
    io_ctx *io = (io_ctx *)ctx;
    if (err != IPC_OK || !line)
        return;

    ipc_msg m;
    if (ipc_parse(IPC_GUI_TO_CONTEST, line, len, &m) != IPC_OK)
        return;

    if (m.op == IPC_START) {
        if (strcmp(m.session, session) != 0)
            return;
        pthread_mutex_lock(&board_lock);
        if (!contest_started && !stopping) {
            contest_started = 1;
            contest_start_ms = mono_ms();
        }
        pthread_mutex_unlock(&board_lock);
        struct itimerval it = {0};
        it.it_interval.tv_sec = 1;
        it.it_value.tv_sec = 1;
        setitimer(ITIMER_REAL, &it, NULL);
        return;
    }

    if (m.op == IPC_DURATION) {
        if (strcmp(m.session, session) != 0 || m.ms == 0)
            return;
        pthread_mutex_lock(&board_lock);
        duration_ms = m.ms;
        int started = contest_started && !stopping;
        uint64_t elapsed = started ? (mono_ms() - contest_start_ms) : 0;
        pthread_mutex_unlock(&board_lock);
        char frame[128];
        snprintf(frame, sizeof(frame), "CONTEST_TIME|%" PRIu64 "|%" PRIu64 "\n", elapsed, (uint64_t)m.ms);
        send_gui_now(io, frame);
        return;
    }

    if (m.op == IPC_SUBMIT) {
        uint64_t now = mono_ms();
        char id[IPC_TOKEN_LEN + 1];
        mint_id(id);

        pthread_mutex_lock(&board_lock);
        int late = (!contest_started || stopping || (now - contest_start_ms) >= duration_ms);
        uint64_t elapsed = contest_started ? (now - contest_start_ms) : 0;
        if (late || io->judge_unavailable) {
            sub_state state = late ? SUB_LATE : SUB_INTERRUPTED;
            submission_rec *s = add_sub_locked(id, m.team, m.key, m.lang, state, elapsed);
            char st_msg[512];
            if (s) {
                format_sub_status(s, st_msg, sizeof(st_msg));
                pthread_mutex_unlock(&board_lock);
                send_gui_now(io, st_msg);
            } else {
                pthread_mutex_unlock(&board_lock);
            }
            return;
        }
        pthread_mutex_unlock(&board_lock);

        char staged_src[256];
        if (stage_submission(id, m.key, m.path, staged_src, sizeof(staged_src)) != 0) {
            pthread_mutex_lock(&board_lock);
            submission_rec *s = add_sub_locked(id, m.team, m.key, m.lang, SUB_JUDGED, elapsed);
            if (s) {
                s->verdict = IPC_IE;
                enqueue_verdict_locked(s, IPC_IE);
                char st_msg[512];
                format_sub_status(s, st_msg, sizeof(st_msg));
                pthread_mutex_unlock(&board_lock);
                send_gui_now(io, st_msg);
            } else {
                pthread_mutex_unlock(&board_lock);
            }
            return;
        }

        pthread_mutex_lock(&board_lock);
        submission_rec *s = add_sub_locked(id, m.team, m.key, m.lang, SUB_QUEUED, elapsed);
        char st_msg[512] = "";
        if (s)
            format_sub_status(s, st_msg, sizeof(st_msg));
        pthread_mutex_unlock(&board_lock);
        if (st_msg[0])
            send_gui_now(io, st_msg);

        ipc_msg sub = {0};
        sub.op = IPC_SUB;
        snprintf(sub.id, sizeof(sub.id), "%s", id);
        sub.lang = m.lang;
        snprintf(sub.path, sizeof(sub.path), "%s", staged_src);
        sub.tl_ms = default_tl_ms;
        sub.ml_kb = default_ml_kb;
        char frame[IPC_MAX_FRAME];
        size_t flen = 0;
        if (ipc_format(IPC_CONTEST_TO_RUNNER, &sub, frame, sizeof(frame), &flen) == IPC_OK)
            ipc_writer_push(&io->to_runner, frame, flen, SEND_DEADLINE_MS);
        return;
    }

    if (m.op == IPC_CANCEL) {
        int ack = IPC_ACK_UNKNOWN;
        char st_msg[512] = "";

        pthread_mutex_lock(&board_lock);
        submission_rec *s = find_sub_locked(m.id);
        if (s) {
            if (s->state == SUB_QUEUED || s->state == SUB_RUNNING) {
                s->state = SUB_CANCELLED;
                ack = IPC_ACK_ACCEPTED;
                format_sub_status(s, st_msg, sizeof(st_msg));
            } else {
                ack = IPC_ACK_TOO_LATE;
            }
        }
        pthread_mutex_unlock(&board_lock);

        if (st_msg[0])
            send_gui_now(io, st_msg);

        ipc_msg resp = {0};
        resp.op = IPC_CANCEL_ACK;
        snprintf(resp.id, sizeof(resp.id), "%s", m.id);
        snprintf(resp.request, sizeof(resp.request), "%s", m.request);
        resp.ack = ack;
        char frame[IPC_MAX_FRAME];
        size_t flen = 0;
        if (ipc_format(IPC_CONTEST_TO_GUI, &resp, frame, sizeof(frame), &flen) == IPC_OK)
            ipc_writer_push(&io->to_gui, frame, flen, SEND_DEADLINE_MS);
        return;
    }

    if (m.op == IPC_SERVICE_DOWN) {
        if (strcmp(m.session, session) != 0) return;
        if (m.role == IPC_ROLE_CHECKER) {
            io->judge_unavailable = 1;
            pthread_mutex_lock(&board_lock);
            for (size_t i = 0; i < nsubs; i++) {
                if (submissions[i].state == SUB_QUEUED || submissions[i].state == SUB_RUNNING) {
                    submissions[i].state = SUB_INTERRUPTED;
                    char st_msg[512];
                    format_sub_status(&submissions[i], st_msg, sizeof(st_msg));
                    queue_gui_line_locked(st_msg);
                }
            }
            pthread_mutex_unlock(&board_lock);
        } else if (m.role == IPC_ROLE_RUNNER && !io->runner_down) {
            io->judge_unavailable = 1;
            io->runner_down = 1;
            io->runner_down_deadline_ms = mono_ms() + RUNNER_DOWN_GRACE_MS;
        }
    }
}

static void on_checker_line(void *ctx, ipc_err err, const char *line, size_t len)
{
    io_ctx *io = (io_ctx *)ctx;
    if (err != IPC_OK || !line)
        return;

    ipc_msg m;
    if (ipc_parse(IPC_CHECKER_TO_CONTEST, line, len, &m) != IPC_OK)
        return;
    if (m.op != IPC_VERDICT)
        return;

    char st_msg[512] = "";
    pthread_mutex_lock(&board_lock);
    submission_rec *s = find_sub_locked(m.id);
    if (s && (s->state == SUB_QUEUED || s->state == SUB_RUNNING)) {
        s->state = SUB_JUDGED;
        s->verdict = m.verdict;
        s->passed = m.passed;
        s->total = m.total;
        format_sub_status(s, st_msg, sizeof(st_msg));
        enqueue_verdict_locked(s, m.verdict);
    }
    pthread_mutex_unlock(&board_lock);

    if (st_msg[0])
        send_gui_now(io, st_msg);
}

static void *intake_worker(void *arg)
{
    (void)arg;
    pthread_sigmask(SIG_UNBLOCK, &handled_sigs, NULL);
    io_ctx io = {0};
    ipc_writer_init(&io.to_runner, fd_c2r, ipc_write, clock_ms);
    ipc_writer_init(&io.to_gui, STDOUT_FILENO, ipc_write, clock_ms);

    /* CANCEL can enqueue both a history update and an acknowledgement. */
    input_stream gui = {.runner_slots = 1, .gui_slots = 2};
    input_stream checker = {.gui_slots = 1};
    ipc_framer_init(&gui.framer);
    ipc_framer_init(&checker.framer);

    /* Emit READY|<session> once endpoints are open. */
    ipc_msg rdy = {.op = IPC_READY};
    snprintf(rdy.session, sizeof(rdy.session), "%s", session);
    char rdy_frame[IPC_MAX_FRAME];
    size_t rdy_len = 0;
    if (ipc_format(IPC_CONTEST_TO_GUI, &rdy, rdy_frame, sizeof(rdy_frame), &rdy_len) == IPC_OK)
        ipc_writer_push(&io.to_gui, rdy_frame, rdy_len, SEND_DEADLINE_MS);

    int stdin_open = 1;
    while (!io.done) {
        if (got_alrm) {
            got_alrm = 0;
            pthread_mutex_lock(&board_lock);
            int started = contest_started && !stopping;
            uint64_t elapsed = started ? (mono_ms() - contest_start_ms) : 0;
            pthread_mutex_unlock(&board_lock);
            if (started) {
                char tmsg[128];
                snprintf(tmsg, sizeof(tmsg), "CONTEST_TIME|%" PRIu64 "|%" PRIu64 "\n",
                         elapsed, duration_ms);
                send_gui_now(&io, tmsg);
            }
        }

        if (io.runner_down && mono_ms() >= io.runner_down_deadline_ms) {
            io.runner_down = 0;
            pthread_mutex_lock(&board_lock);
            for (size_t i = 0; i < nsubs; i++) {
                if (submissions[i].state == SUB_QUEUED || submissions[i].state == SUB_RUNNING) {
                    submissions[i].state = SUB_JUDGED;
                    submissions[i].verdict = IPC_IE;
                    char st_msg[512];
                    format_sub_status(&submissions[i], st_msg, sizeof(st_msg));
                    queue_gui_line_locked(st_msg);
                    enqueue_verdict_locked(&submissions[i], IPC_IE);
                }
            }
            pthread_mutex_unlock(&board_lock);
        }

        flush_notifications(&io);

        if (got_int || !stdin_open) {
            pthread_mutex_lock(&board_lock);
            stopping = 1;
            pthread_mutex_unlock(&board_lock);
            struct itimerval zero = {0};
            setitimer(ITIMER_REAL, &zero, NULL);
            sem_post(&board_pending);
            io.done = 1;
            break;
        }

        ipc_writer_flush(&io.to_runner);
        ipc_writer_flush(&io.to_gui);
        if (io.to_runner.broken || io.to_gui.broken) {
            pthread_mutex_lock(&board_lock);
            stopping = 1;
            pthread_mutex_unlock(&board_lock);
            sem_post(&board_pending);
            break;
        }
        feed_pending(&checker, on_checker_line, &io);
        feed_pending(&gui, on_gui_line, &io);

        struct pollfd pfds[5];
        nfds_t nfds = 0;
        int idx_in = -1, idx_c2c = -1, idx_wake = -1, idx_tr = -1, idx_tg = -1;

        if (stdin_open && gui.offset == gui.size && room_for_input(&io, &gui)) {
            idx_in = (int)nfds;
            pfds[nfds++] = (struct pollfd){.fd = STDIN_FILENO, .events = POLLIN};
        }
        if (checker.offset == checker.size && room_for_input(&io, &checker)) {
            idx_c2c = (int)nfds;
            pfds[nfds++] = (struct pollfd){.fd = fd_c2c, .events = POLLIN};
        }
        idx_wake = (int)nfds;
        pfds[nfds++] = (struct pollfd){.fd = wake[0], .events = POLLIN};
        if (ipc_writer_pending(&io.to_runner) > 0) {
            idx_tr = (int)nfds;
            pfds[nfds++] = (struct pollfd){.fd = fd_c2r, .events = POLLOUT};
        }
        if (ipc_writer_pending(&io.to_gui) > 0) {
            idx_tg = (int)nfds;
            pfds[nfds++] = (struct pollfd){.fd = STDOUT_FILENO, .events = POLLOUT};
        }

        int timeout = 100;
        int t1 = ipc_writer_timeout_ms(&io.to_runner);
        int t2 = ipc_writer_timeout_ms(&io.to_gui);
        if (t1 >= 0 && t1 < timeout) timeout = t1;
        if (t2 >= 0 && t2 < timeout) timeout = t2;

        int pr = poll(pfds, nfds, timeout);
        if (pr < 0) {
            if (errno == EINTR)
                continue;
            break;
        }

        if (idx_wake >= 0 && (pfds[idx_wake].revents & POLLIN)) {
            char drain[64];
            while (read(wake[0], drain, sizeof(drain)) > 0) {}
        }
        if (idx_in >= 0 && (pfds[idx_in].revents & (POLLIN | POLLHUP | POLLERR))) {
            stdin_open = receive_chunk(&gui, STDIN_FILENO);
            feed_pending(&gui, on_gui_line, &io);
        }
        if (idx_c2c >= 0 && (pfds[idx_c2c].revents & POLLIN) &&
            receive_chunk(&checker, fd_c2c)) {
            feed_pending(&checker, on_checker_line, &io);
        }
        if (idx_tr >= 0 && (pfds[idx_tr].revents & POLLOUT))
            ipc_writer_flush(&io.to_runner);
        if (idx_tg >= 0 && (pfds[idx_tg].revents & POLLOUT))
            ipc_writer_flush(&io.to_gui);
    }

    /* Flush remaining queued GUI/Runner frames briefly before exiting. */
    for (int i = 0; i < 20; i++) {
        flush_notifications(&io);
        ipc_writer_flush(&io.to_runner);
        ipc_writer_flush(&io.to_gui);
        if (ipc_writer_pending(&io.to_runner) == 0 && ipc_writer_pending(&io.to_gui) == 0 &&
            !io.notifications)
            break;
        usleep(5000);
    }
    free_lines(io.notifications, io.notifications_size);
    return NULL;
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: sharunner-contest <session> <sha-score> [--duration-ms MS] [--tl-ms MS] [--ml-kb KB] [--save-path PATH]\n");
        return 2;
    }

    snprintf(session, sizeof(session), "%s", argv[1]);
    score_exe = argv[2];
    for (int i = 3; i + 1 < argc; i += 2) {
        if (strcmp(argv[i], "--duration-ms") == 0)
            duration_ms = strtoull(argv[i + 1], NULL, 10);
        else if (strcmp(argv[i], "--tl-ms") == 0)
            default_tl_ms = (uint32_t)strtoul(argv[i + 1], NULL, 10);
        else if (strcmp(argv[i], "--ml-kb") == 0)
            default_ml_kb = (uint32_t)strtoul(argv[i + 1], NULL, 10);
        else if (strcmp(argv[i], "--save-path") == 0)
            save_path = argv[i + 1];
    }

    signal(SIGPIPE, SIG_IGN);

    if (pipe2(wake, O_NONBLOCK | O_CLOEXEC) != 0)
        return 1;
    if (ipc_fifo_open(ROOT "/contest_to_runner.fifo", &fd_c2r) != IPC_OK ||
        ipc_fifo_open(ROOT "/checker_to_contest.fifo", &fd_c2c) != IPC_OK) {
        fprintf(stderr, "contest: failed to open FIFOs under %s\n", ROOT);
        return 1;
    }

    if (sem_init(&board_pending, 0, 0) != 0)
        return 1;

    struct sigaction sa_alrm = {0};
    sa_alrm.sa_handler = on_sigalrm;
    sigemptyset(&sa_alrm.sa_mask);
    sigaction(SIGALRM, &sa_alrm, NULL);

    struct sigaction sa_int = {0};
    sa_int.sa_handler = on_sigint;
    sigemptyset(&sa_int.sa_mask);
    sigaction(SIGINT, &sa_int, NULL);

    /* Only intake_worker unblocks SIGALRM and SIGINT so handlers run on its thread. */
    sigemptyset(&handled_sigs);
    sigaddset(&handled_sigs, SIGALRM);
    sigaddset(&handled_sigs, SIGINT);
    pthread_sigmask(SIG_BLOCK, &handled_sigs, NULL);

    /* Explicit attributes for both threads; standings thread gets a 2-page guard size (G11-S-M4). */
    long page_sz = sysconf(_SC_PAGESIZE);
    if (page_sz <= 0)
        page_sz = 4096;

    pthread_attr_t intake_attr, stand_attr;
    pthread_attr_init(&intake_attr);
    pthread_attr_init(&stand_attr);
    pthread_attr_setguardsize(&stand_attr, 2 * (size_t)page_sz);

    pthread_t th_intake, th_stand;
    if (pthread_create(&th_stand, &stand_attr, standings_worker, NULL) != 0)
        return 1;
    if (pthread_create(&th_intake, &intake_attr, intake_worker, NULL) != 0)
        return 1;

    pthread_attr_destroy(&intake_attr);
    pthread_attr_destroy(&stand_attr);

    pthread_join(th_intake, NULL);
    pthread_join(th_stand, NULL);
    const int saved = save_standings_file();
    if (saved != 0) fprintf(stderr, "Contest: failed to save standings.\n");
    if (!scoring_ok) fprintf(stderr, "Contest: standings did not include every verdict.\n");

    /* Emit STOPPED|<session> after both worker threads and sha-score have exited. */
    ipc_msg stop_msg = {.op = IPC_STOPPED};
    snprintf(stop_msg.session, sizeof(stop_msg.session), "%s", session);
    char stop_frame[IPC_MAX_FRAME];
    size_t stop_len = 0;
    if (ipc_format(IPC_CONTEST_TO_GUI, &stop_msg, stop_frame, sizeof(stop_frame), &stop_len) == IPC_OK) {
        ssize_t ignored = write(STDOUT_FILENO, stop_frame, stop_len);
        (void)ignored;
    }

    close(fd_c2r);
    close(fd_c2c);
    close(wake[0]);
    close(wake[1]);
    sem_destroy(&board_pending);

    free(submissions);
    free(pending_queue);
    free(committed_history);
    free_lines(standings_lines, nstandings);
    free_lines(gui_outbox, noutbox);
    return saved == 0 && scoring_ok ? 0 : 1;
}
