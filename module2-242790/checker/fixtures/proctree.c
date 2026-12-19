/* proctree <processes 1..64> <depth 1..8> [ignore-term]
 *
 * Without arguments the same words are read from stdin, so it can be submitted as a Run Code
 * program with them as its input.
 *
 * A controlled process tree for Cancel and Clean Kill: exactly that many processes in the caller's
 * process group, min(depth, processes) levels deep. Each writes '.' once its children exist, then
 * sleeps until a signal ends it. */
#define _POSIX_C_SOURCE 200809L
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* A node owns `size` processes (itself included) over at most `levels` levels. A new child starts
 * over at the top of the loop with its own share. */
static void grow(int size, int levels) {
    int rest, chain, i;
again:
    rest = size - 1;
    chain = rest < levels - 1 ? rest : levels - 1; /* one branch reaches full depth */
    for (i = 0; i < 1 + rest - chain; i++) { /* child 0 is that branch, the others are leaves */
        pid_t child;
        if (i == 0 && chain == 0) continue;
        child = fork();
        if (child < 0) _exit(1);
        if (child == 0) {
            size = i == 0 ? chain : 1;
            levels = i == 0 ? levels - 1 : 1;
            goto again;
        }
    }
    if (write(STDOUT_FILENO, ".", 1) != 1) _exit(1);
    for (;;) pause();
}

static int number(const char *s, int max) {
    char *end;
    long v = strtol(s, &end, 10);
    return *s && !*end && v >= 1 && v <= max ? (int)v : 0;
}

int main(int argc, char **argv) {
    static char words[3][16];
    char *args[4] = {0};
    int size, levels, i;
    if (argc == 1) {
        int n = scanf("%15s %15s %15s", words[0], words[1], words[2]);
        for (i = 0; i < n; i++) args[i + 1] = words[i];
        argc = n > 0 ? n + 1 : 1;
        argv = args;
    }
    if (argc < 3 || argc > 4 || !(size = number(argv[1], 64)) || !(levels = number(argv[2], 8)) ||
        (size > 1 && levels < 2) || (argc == 4 && strcmp(argv[3], "ignore-term") != 0)) {
        fprintf(stderr, "usage: proctree <processes 1..64> <depth 1..8> [ignore-term]\n");
        return 2;
    }
    if (argc == 4) signal(SIGTERM, SIG_IGN); /* before the first fork: every descendant inherits */
    grow(size, levels);
}
