#pragma once

#include <sys/types.h>

struct HostEvent {
    enum Kind { started, limit, cleanup, done } kind;
    pid_t pid = 0;
    int reaped = 0;
    int remaining = 0;
    long cpu_ms = 0;
    long peak_kb = 0;
    bool group_clean = true;
    bool cancelled = false;
    char text[32]{};
};

int execution_host(int argc, char** argv);
