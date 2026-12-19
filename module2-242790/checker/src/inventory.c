#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "inventory.h"

#define PATH_LEN 4096

struct inventory {
    pthread_mutex_t lock;
    char dir[PATH_LEN];
    size_t count;
    engine_problem *problems;
};

/* Regular files only, never through a link. */
static int open_input(const char *path) {
    struct stat st;
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd >= 0 && (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode))) {
        close(fd);
        return -1;
    }
    return fd;
}

/* Keys are path segments on the wire, so the same characters only. */
static int key_ok(const char *key) {
    size_t n = strlen(key);
    return n > 0 && n <= ENGINE_KEY_LEN && key[0] != '.' &&
           strspn(key, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") == n;
}

static int copy_file(const char *from, const char *to) {
    char buf[8192];
    ssize_t n = -1;
    int in = open_input(from), out;
    if (in < 0) return -1;
    unlink(to); /* a copy left by an earlier run is read-only */
    out = open(to, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0400);
    while (out >= 0 && (n = read(in, buf, sizeof buf)) > 0)
        if (write(out, buf, (size_t)n) != n) {
            n = -1;
            break;
        }
    if (out >= 0) close(out);
    close(in);
    return n == 0 ? 0 : -1;
}

/* Reads at most cap-1 bytes of a small text file; -1 if absent or unreadable. */
static ssize_t read_text(const char *path, char *buf, size_t cap) {
    int fd = open_input(path);
    ssize_t n;
    if (fd < 0) return -1;
    n = read(fd, buf, cap - 1);
    close(fd);
    if (n >= 0) buf[n] = '\0';
    return n;
}

/* The optional `samples` file: how many leading tests the user may see. None by default. */
static int read_samples(const char *path, uint32_t inputs, uint32_t *out) {
    char text[16], *end;
    struct stat st;
    unsigned long n;
    *out = 0;
    if (lstat(path, &st) != 0) return errno == ENOENT ? 0 : -1;
    if (read_text(path, text, sizeof text) < 1 || text[0] < '0' || text[0] > '9') return -1;
    n = strtoul(text, &end, 10);
    if ((*end != '\0' && strcmp(end, "\n") != 0) || n > inputs) return -1;
    *out = (uint32_t)n;
    return 0;
}

static int publish_one(const char *dir, const char *key, engine_problem *p) {
    char from[PATH_LEN], to[PATH_LEN], mode[16];
    struct dirent *d;
    struct stat st;
    uint32_t inputs = 0, files_seen = 0, i;
    DIR *files;

    memset(p, 0, sizeof *p);
    strcpy(p->key, key);
    p->trim = 1;
    snprintf(from, sizeof from, "%s/%s/mode", dir, key);
    if (lstat(from, &st) == 0) {
        if (read_text(from, mode, sizeof mode) < 0) return -1;
        mode[strcspn(mode, "\n")] = '\0';
        if (strcmp(mode, "exact") == 0) p->trim = 0;
        else if (strcmp(mode, "trim") != 0) return -1;
    }

    snprintf(from, sizeof from, "%s/%s", dir, key);
    if (!(files = opendir(from))) return -1;
    while ((d = readdir(files))) {
        size_t n = strlen(d->d_name);
        if (d->d_name[0] == '.' || strcmp(d->d_name, "mode") == 0 ||
            strcmp(d->d_name, "samples") == 0 || strcmp(d->d_name, "statement.txt") == 0 ||
            strcmp(d->d_name, "solution.txt") == 0)
            continue;
        files_seen++;
        if (n > 3 && strcmp(d->d_name + n - 3, ".in") == 0) inputs++;
    }
    closedir(files);
    /* anything but the pairs 1..inputs would mean a test is silently dropped */
    if (inputs == 0 || files_seen != 2 * inputs) return -1;
    snprintf(from, sizeof from, "%s/%s/samples", dir, key);
    if (read_samples(from, inputs, &p->samples) != 0) return -1;

    snprintf(to, sizeof to, SHARUNNER_ROOT "/tests/%s", key);
    if (mkdir(to, 0700) != 0 && errno != EEXIST) return -1;
    /* numbering must be 1..inputs, each with an expected output */
    for (i = 1; i <= inputs; i++) {
        static const char *const ext[] = {"in", "out"};
        int e;
        for (e = 0; e < 2; e++) {
            snprintf(from, sizeof from, "%s/%s/%u.%s", dir, key, (unsigned)i, ext[e]);
            snprintf(to, sizeof to, SHARUNNER_ROOT "/tests/%s/%u.%s", key, (unsigned)i, ext[e]);
            if (copy_file(from, to) != 0) return -1;
        }
    }
    p->total = inputs;
    return 0;
}

inventory *inventory_publish(const char *dir) {
    inventory *inv = calloc(1, sizeof *inv);
    struct dirent *d;
    DIR *problems = opendir(dir);
    if (inv && (strlen(dir) >= sizeof inv->dir || pthread_mutex_init(&inv->lock, 0) != 0)) {
        free(inv);
        inv = NULL;
    }
    if (!inv || !problems || (mkdir(SHARUNNER_ROOT "/tests", 0700) != 0 && errno != EEXIST)) goto fail;
    strcpy(inv->dir, dir);
    while ((d = readdir(problems))) {
        engine_problem *grown;
        if (d->d_name[0] == '.') continue;
        grown = realloc(inv->problems, (inv->count + 1) * sizeof *grown);
        if (!grown) goto fail;
        inv->problems = grown;
        if (!key_ok(d->d_name) || publish_one(dir, d->d_name, &inv->problems[inv->count]) != 0) {
            fprintf(stderr, "checker: invalid problem '%s'\n", d->d_name);
            goto fail;
        }
        inv->count++;
    }
    closedir(problems);
    return inv;
fail:
    fprintf(stderr, "checker: cannot publish problems from %s\n", dir);
    if (problems) closedir(problems);
    if (inv) {
        pthread_mutex_destroy(&inv->lock);
        free(inv->problems);
    }
    free(inv);
    return 0;
}

int inventory_lookup(void *ctx, const char *id, engine_problem *out) {
    inventory *inv = ctx;
    char path[PATH_LEN], key[ENGINE_KEY_LEN + 3];
    ssize_t n;
    size_t i;
    snprintf(path, sizeof path, SHARUNNER_ROOT "/stage/%s/manifest", id);
    n = read_text(path, key, sizeof key);
    if (n < 1 || key[n - 1] != '\n') return -1;
    key[n - 1] = '\0';
    /* A problem added after startup is published on first use. Tests already published never change. */
    pthread_mutex_lock(&inv->lock);
    for (i = 0; i < inv->count; i++)
        if (strcmp(inv->problems[i].key, key) == 0) {
            *out = inv->problems[i];
            pthread_mutex_unlock(&inv->lock);
            return 0;
        }
    if (key_ok(key)) {
        engine_problem added;
        engine_problem *grown;
        if (publish_one(inv->dir, key, &added) == 0 &&
            (grown = realloc(inv->problems, (inv->count + 1) * sizeof *grown))) {
            inv->problems = grown;
            grown[inv->count++] = added;
            *out = added;
            pthread_mutex_unlock(&inv->lock);
            return 0;
        }
    }
    pthread_mutex_unlock(&inv->lock);
    return -1;
}
