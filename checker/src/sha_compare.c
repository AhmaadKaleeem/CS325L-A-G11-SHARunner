/* sha-compare <expected> <actual> <exact|trim>: prints "AC" or "WA line=N"; exit 2 on any error. */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* Submitted output is untrusted: only this much of a file is ever read. Proposed limit (DEC-15). */
#define CAP (16u << 20)

typedef struct {
    FILE *f;
    char *data; /* the file's first CAP bytes */
    int truncated;
    char *buf;
    size_t cap;
    ssize_t len; /* -1 at end of file */
} line;

/* Never block on or follow what a submitted program may have left behind. */
static int open_regular(const char *path, line *l) {
    struct stat st;
    size_t size = 0;
    ssize_t n = 0;
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    memset(l, 0, sizeof *l);
    if (fd < 0 || fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) return -1;
    if (!(l->data = malloc(CAP + 1))) return -1;
    while (size <= CAP && (n = read(fd, l->data + size, CAP + 1 - size)) > 0) size += (size_t)n;
    close(fd);
    if (n < 0) return -1;
    l->truncated = size > CAP;
    l->f = fmemopen(l->data, l->truncated ? CAP : size, "rb");
    return l->f ? 0 : -1;
}

static int next(line *l, int trim) {
    l->len = getline(&l->buf, &l->cap, l->f);
    if (l->len < 0) return ferror(l->f) || !feof(l->f) ? -1 : 0;
    if (trim)
        while (l->len && strchr(" \t\r\n", l->buf[l->len - 1]) && l->buf[l->len - 1]) l->len--;
    return 0;
}

static void done(line *l) {
    fclose(l->f);
    free(l->data);
    free(l->buf);
}

int main(int argc, char **argv) {
    line e, a;
    unsigned long n;
    unsigned long wrong = 0;
    int trim;
    if (argc != 4 || (strcmp(argv[3], "trim") != 0 && strcmp(argv[3], "exact") != 0)) return 2;
    trim = argv[3][0] == 't';
    if (open_regular(argv[1], &e) != 0 || open_regular(argv[2], &a) != 0 || e.truncated) return 2;
    for (n = 1;; n++) {
        if (next(&e, trim) != 0 || next(&a, trim) != 0) return 2;
        if (e.len < 0 && a.len < 0) break;
        /* in trim mode a missing line equals a blank one */
        if (trim && e.len <= 0 && a.len <= 0) continue;
        if (e.len != a.len || memcmp(e.buf, a.buf, (size_t)e.len) != 0) {
            wrong = n;
            break;
        }
    }
    if (!wrong && a.truncated) wrong = n; /* what was not read cannot be accepted */
    done(&e);
    done(&a);
    if (wrong)
        printf("WA line=%lu\n", wrong);
    else
        puts("AC");
    return 0;
}
