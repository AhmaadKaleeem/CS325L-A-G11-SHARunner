#include <string.h>
#include "check.h"
#include "sharunner/ipc.h"

#define A "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
#define B "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"
#define ROOT "/tmp/sharunner/"

static ipc_msg m;

static ipc_err parse(ipc_channel ch, const char *line) {
    return ipc_parse(ch, line, strlen(line), &m);
}

/* Each valid frame must survive parse -> format unchanged. */
static const struct { ipc_channel ch; const char *line; } valid[] = {
    {IPC_CONTEST_TO_RUNNER, "SUB|" A "|cpp|" ROOT "stage/" A "/main.cpp|1000|65536"},
    {IPC_RUNNER_TO_CHECKER, "COMPILED|" A "|OK|" ROOT "run/" A "/program"},
    {IPC_RUNNER_TO_CHECKER, "COMPILED|" A "|CE|-"},
    {IPC_RUNNER_TO_CHECKER, "RES|" A "|1|EXIT:0|12|1536|" ROOT "run/" A "/test-1.out"},
    {IPC_RUNNER_TO_CHECKER, "RES|" A "|2|SIG:11|0|0|-"},
    {IPC_RUNNER_TO_CHECKER, "RES|" A "|2|TLE|1000|1536|-"},
    {IPC_RUNNER_TO_CHECKER, "LIMIT|" A "|1|MLE"},
    {IPC_CHECKER_TO_RUNNER, "RUN|" A "|1|" ROOT "tests/sum-01/1.in"},
    {IPC_CHECKER_TO_CONTEST, "VERDICT|" A "|AC|1/1"},
    {IPC_CHECKER_TO_CONTEST, "VERDICT|" A "|CE|0/0"},
    {IPC_CHECKER_TO_GUI, "VERDICT|" A "|WA|1/3"},
    {IPC_CHECKER_TO_GUI, "EVAL|" A "|sum-01|3"},
    {IPC_CHECKER_TO_GUI, "EVAL|" A "|-|0"},
    {IPC_CHECKER_TO_GUI, "TEST|" A "|2|WA|7|" ROOT "run/" A "/test-2.out"},
    {IPC_CHECKER_TO_GUI, "TEST|" A "|3|TLE|0|-"},
    {IPC_CHECKER_TO_GUI, "READY|" B},
    {IPC_RUNNER_TO_GUI, "STOPPED|" B},
    {IPC_GUI_TO_CHECKER, "SERVICE_DOWN|" B "|runner|exit"},
    {IPC_GUI_TO_CONTEST, "START|" B},
    {IPC_GUI_TO_CHECKER, "CANCEL|" A "|" B},
    {IPC_GUI_TO_RUNNER, "CUSTOM|" A "|python|" ROOT "custom/main.py|" ROOT "custom/in|1000|65536"},
    {IPC_CHECKER_TO_GUI, "CANCEL_ACK|" A "|" B "|STOPPED"},
    {IPC_RUNNER_TO_GUI, "CLEANUP|" A "|0|CLEANED|0|0"},
    {IPC_RUNNER_TO_GUI, "LIMIT|" A "|0|TLE"},
    {IPC_RUNNER_TO_GUI, "CUSTOM_RESULT|" A "|EXIT:1|5|900|-"},
    {IPC_RUNNER_TO_GUI, "CUSTOM_CE|" A "|" ROOT "run/" A "/diag.txt"},
    {IPC_RUNNER_TO_GUI, "CUSTOM_COMPILED|" A},
    {IPC_RUNNER_TO_GUI, "CUSTOM_RESULT|" A "|OLE|900|4096|-"},
    {IPC_CHECKER_TO_GUI, "QUEUE_STATUS|0|1"},
    {IPC_CHECKER_TO_GUI, "RELEASE|" A},
    {IPC_GUI_TO_RUNNER, "RELEASE|" A},
    {IPC_GUI_TO_CONTEST, "SUBMIT|alice|sum-01|cpp|/tmp/sol.cpp"},
    {IPC_GUI_TO_CONTEST, "SUBMIT|.team_1|sum-01|c|/tmp/sol.c"},
    {IPC_GUI_TO_CONTEST, "DURATION|" B "|5400000"},
};

static const struct { ipc_channel ch; const char *line; ipc_err err; } invalid[] = {
    {IPC_CHECKER_TO_RUNNER, "NOPE|" A, IPC_ERR_OPCODE},
    {IPC_RUNNER_TO_CHECKER, "RES|" A "|1|OLE|5|900|-", IPC_ERR_VALUE},
    {IPC_CHECKER_TO_RUNNER, "VERDICT|" A "|AC|1/1", IPC_ERR_CHANNEL},
    {IPC_CHECKER_TO_RUNNER, "RUN|" A "|1", IPC_ERR_FIELDS},
    {IPC_CHECKER_TO_RUNNER, "RUN|" A "|1|" ROOT "tests/x|y", IPC_ERR_FIELDS},
    {IPC_CHECKER_TO_RUNNER, "RUN|" A "|0|" ROOT "tests/1.in", IPC_ERR_VALUE},
    {IPC_CHECKER_TO_RUNNER, "RUN|" A "|+1|" ROOT "tests/1.in", IPC_ERR_VALUE},
    {IPC_CHECKER_TO_RUNNER, "RUN|" A "|4294967296|" ROOT "tests/1.in", IPC_ERR_VALUE},
    {IPC_CHECKER_TO_RUNNER, "RUN|" A "|1|" ROOT "tests/1.in\r", IPC_ERR_BYTE},
    {IPC_CHECKER_TO_RUNNER, "RUN|AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA|1|" ROOT "tests/1.in", IPC_ERR_VALUE},
    {IPC_CHECKER_TO_RUNNER, "RUN|abc|1|" ROOT "tests/1.in", IPC_ERR_VALUE},
    {IPC_CHECKER_TO_RUNNER, "RUN|" A "|1|/etc/passwd", IPC_ERR_PATH},
    {IPC_CHECKER_TO_RUNNER, "RUN|" A "|1|" ROOT "tests/../x", IPC_ERR_PATH},
    {IPC_CHECKER_TO_RUNNER, "RUN|" A "|1|" ROOT "tests//x", IPC_ERR_PATH},
    {IPC_CHECKER_TO_RUNNER, "RUN|" A "|1|" ROOT "tests/./x", IPC_ERR_PATH},
    {IPC_CHECKER_TO_RUNNER, "RUN|" A "|1|" ROOT "tests/a b", IPC_ERR_PATH},
    {IPC_CHECKER_TO_RUNNER, "RUN|" A "|1|" ROOT "run/" A "/x", IPC_ERR_PATH},
    {IPC_CONTEST_TO_RUNNER, "SUB|" A "|java|" ROOT "stage/" A "/m|1000|65536", IPC_ERR_VALUE},
    {IPC_CONTEST_TO_RUNNER, "SUB|" A "|c|" ROOT "stage/" B "/m.c|1000|65536", IPC_ERR_PATH},
    {IPC_CONTEST_TO_RUNNER, "SUB|" A "|c|" ROOT "stage/" A "/m.c|0|65536", IPC_ERR_VALUE},
    {IPC_CONTEST_TO_RUNNER, "SUB|" A "|c|" ROOT "stage/" A "/m.c|1000|0", IPC_ERR_VALUE},
    {IPC_RUNNER_TO_CHECKER, "COMPILED|" A "|OK|-", IPC_ERR_PATH},
    {IPC_RUNNER_TO_CHECKER, "COMPILED|" A "|CE|" ROOT "run/" A "/p", IPC_ERR_PATH},
    {IPC_RUNNER_TO_CHECKER, "COMPILED|" A "|OK|" ROOT "run/" B "/p", IPC_ERR_PATH},
    {IPC_RUNNER_TO_CHECKER, "RES|" A "|1|EXIT:256|0|0|-", IPC_ERR_VALUE},
    {IPC_RUNNER_TO_CHECKER, "RES|" A "|1|SIG:0|0|0|-", IPC_ERR_VALUE},
    {IPC_RUNNER_TO_CHECKER, "RES|" A "|1|OOM|0|0|-", IPC_ERR_VALUE},
    {IPC_RUNNER_TO_CHECKER, "LIMIT|" A "|0|TLE", IPC_ERR_VALUE},
    {IPC_RUNNER_TO_GUI, "LIMIT|" A "|1|TLE", IPC_ERR_VALUE},
    {IPC_CHECKER_TO_CONTEST, "VERDICT|" A "|AC|2/1", IPC_ERR_VALUE},
    {IPC_CHECKER_TO_CONTEST, "VERDICT|" A "|AC|1", IPC_ERR_VALUE},
    {IPC_CHECKER_TO_CONTEST, "VERDICT|" A "|OK|1/1", IPC_ERR_VALUE},
    {IPC_GUI_TO_CHECKER, "SERVICE_DOWN|" B "|gui|exit", IPC_ERR_VALUE},
    {IPC_GUI_TO_CONTEST, "SUBMIT|alice|sum-01|cpp|/tmp/../sol.cpp", IPC_ERR_PATH},
    {IPC_GUI_TO_CONTEST, "SUBMIT||sum-01|cpp|/tmp/sol.cpp", IPC_ERR_VALUE},
    {IPC_GUI_TO_CONTEST, "SUBMIT|alice|.draft|c|/tmp/sol.c", IPC_ERR_VALUE},
    {IPC_GUI_TO_CONTEST, "DURATION|" B "|-5", IPC_ERR_VALUE},
    {IPC_GUI_TO_CONTEST, "DURATION|" B, IPC_ERR_FIELDS},
    {IPC_CONTEST_TO_GUI, "DURATION|" B "|60000", IPC_ERR_CHANNEL},
};

int main(void) {
    static char out[IPC_MAX_FRAME];
    size_t i, len;

    for (i = 0; i < sizeof valid / sizeof *valid; i++) {
        ipc_err e = parse(valid[i].ch, valid[i].line);
        if (e != IPC_OK) fprintf(stderr, "rejected (%d): %s\n", (int)e, valid[i].line);
        CHECK(e == IPC_OK);
        if (e != IPC_OK) continue;
        CHECK(ipc_format(valid[i].ch, &m, out, sizeof out, &len) == IPC_OK);
        CHECK(len == strlen(valid[i].line) + 1 && out[len - 1] == '\n');
        CHECK(memcmp(out, valid[i].line, len - 1) == 0);
    }
    for (i = 0; i < sizeof invalid / sizeof *invalid; i++) {
        ipc_err e = parse(invalid[i].ch, invalid[i].line);
        if (e != invalid[i].err) fprintf(stderr, "got %d: %s\n", (int)e, invalid[i].line);
        CHECK(e == invalid[i].err);
    }

    /* decoded values */
    CHECK(parse(IPC_RUNNER_TO_CHECKER, "RES|" A "|3|SIG:9|12|1536|-") == IPC_OK);
    CHECK(m.op == IPC_RES && m.test == 3 && m.exit_kind == IPC_EXIT_SIGNAL);
    CHECK(m.exit_value == 9 && m.ms == 12 && m.kb == 1536);
    CHECK(strcmp(m.id, A) == 0 && strcmp(m.path, "-") == 0);

    /* nothing from the previous frame survives */
    CHECK(parse(IPC_CHECKER_TO_GUI, "RELEASE|" A) == IPC_OK);
    CHECK(m.test == 0 && m.ms == 0 && m.kb == 0 && m.exit_kind == 0 && m.exit_value == 0);

    /* embedded NUL */
    CHECK(ipc_parse(IPC_CHECKER_TO_GUI, "RELEASE|" A "\0x", 42, &m) == IPC_ERR_BYTE);

    /* formatting refuses what parsing would refuse */
    memset(&m, 0, sizeof m);
    m.op = IPC_RUN;
    strcpy(m.id, A);
    m.test = 1;
    strcpy(m.path, ROOT "tests/1|2");
    CHECK(ipc_format(IPC_CHECKER_TO_RUNNER, &m, out, sizeof out, &len) == IPC_ERR_FIELDS);
    strcpy(m.path, ROOT "tests/1.in");
    CHECK(ipc_format(IPC_CHECKER_TO_RUNNER, &m, out, 10, &len) == IPC_ERR_SPACE);
    m.op = IPC_VERDICT;
    m.verdict = 99;
    CHECK(ipc_format(IPC_CHECKER_TO_CONTEST, &m, out, sizeof out, &len) == IPC_ERR_VALUE);
    DONE();
}
