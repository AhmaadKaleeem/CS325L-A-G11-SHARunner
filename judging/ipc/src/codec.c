/* Table-driven frame codec: one row per opcode, one reader/writer per field kind. */
#include <stdio.h>
#include <string.h>
#include "sharunner/ipc.h"

#define ROOT "/tmp/sharunner/"
#define MAX_FIELDS 8 /* longest row: opcode + 6 fields */
#define ON(c) (1u << IPC_##c)
#define SERVICES_TO_GUI (ON(CONTEST_TO_GUI) | ON(RUNNER_TO_GUI) | ON(CHECKER_TO_GUI))
#define GUI_TO_SERVICES (ON(GUI_TO_CONTEST) | ON(GUI_TO_RUNNER) | ON(GUI_TO_CHECKER))

typedef enum {
    F_END = 0, F_ID, F_SESSION, F_REQUEST,
    F_LANG, F_COMPILE, F_VERDICT, F_KIND, F_ROLE, F_REASON, F_ACK, F_CLEANUP,
    F_EXIT, F_RATIO,
    F_TEST, F_TEST_ANY, F_TL, F_ML, F_MS, F_KB, F_REAPED, F_REMAINING, F_PENDING, F_ACTIVE,
    F_SRC, F_BIN, F_OUT, F_IN, F_DIAG, F_CSRC, F_CIN, F_KEY, F_TEAM, F_ANYPATH, F_TOTAL, F_LINE
} field;

static const struct {
    const char *name;
    unsigned channels;
    field f[MAX_FIELDS - 1];
} OPS[IPC_OP_COUNT] = {
    [IPC_SUB] = {"SUB", ON(CONTEST_TO_RUNNER), {F_ID, F_LANG, F_SRC, F_TL, F_ML}},
    [IPC_COMPILED] = {"COMPILED", ON(RUNNER_TO_CHECKER), {F_ID, F_COMPILE, F_BIN}},
    [IPC_RES] = {"RES", ON(RUNNER_TO_CHECKER), {F_ID, F_TEST, F_EXIT, F_MS, F_KB, F_OUT}},
    [IPC_RUN] = {"RUN", ON(CHECKER_TO_RUNNER), {F_ID, F_TEST, F_IN}},
    [IPC_VERDICT] = {"VERDICT", ON(CHECKER_TO_CONTEST) | ON(CHECKER_TO_GUI), {F_ID, F_VERDICT, F_RATIO}},
    [IPC_LIMIT] = {"LIMIT", ON(RUNNER_TO_CHECKER) | ON(RUNNER_TO_GUI), {F_ID, F_TEST_ANY, F_KIND}},
    [IPC_READY] = {"READY", SERVICES_TO_GUI, {F_SESSION}},
    [IPC_STOPPED] = {"STOPPED", SERVICES_TO_GUI, {F_SESSION}},
    [IPC_SERVICE_DOWN] = {"SERVICE_DOWN", GUI_TO_SERVICES, {F_SESSION, F_ROLE, F_REASON}},
    [IPC_START] = {"START", ON(GUI_TO_CONTEST), {F_SESSION}},
    [IPC_CANCEL] = {"CANCEL", GUI_TO_SERVICES, {F_ID, F_REQUEST}},
    [IPC_CUSTOM] = {"CUSTOM", ON(GUI_TO_RUNNER), {F_ID, F_LANG, F_CSRC, F_CIN, F_TL, F_ML}},
    [IPC_CANCEL_ACK] = {"CANCEL_ACK", SERVICES_TO_GUI, {F_ID, F_REQUEST, F_ACK}},
    [IPC_CLEANUP] = {"CLEANUP", ON(RUNNER_TO_GUI), {F_ID, F_TEST_ANY, F_CLEANUP, F_REAPED, F_REMAINING}},
    [IPC_CUSTOM_RESULT] = {"CUSTOM_RESULT", ON(RUNNER_TO_GUI), {F_ID, F_EXIT, F_MS, F_KB, F_OUT}},
    [IPC_CUSTOM_CE] = {"CUSTOM_CE", ON(RUNNER_TO_GUI), {F_ID, F_DIAG}},
    [IPC_CUSTOM_COMPILED] = {"CUSTOM_COMPILED", ON(RUNNER_TO_GUI), {F_ID}},
    [IPC_QUEUE_STATUS] = {"QUEUE_STATUS", ON(CHECKER_TO_GUI), {F_PENDING, F_ACTIVE}},
    [IPC_RELEASE] = {"RELEASE", ON(CHECKER_TO_GUI) | ON(GUI_TO_RUNNER), {F_ID}},
    [IPC_EVAL] = {"EVAL", ON(CHECKER_TO_GUI), {F_ID, F_KEY, F_TOTAL}},
    [IPC_TEST_DONE] = {"TEST", ON(CHECKER_TO_GUI), {F_ID, F_TEST, F_VERDICT, F_LINE, F_OUT}},
    [IPC_SUBMIT] = {"SUBMIT", ON(GUI_TO_CONTEST), {F_TEAM, F_KEY, F_LANG, F_ANYPATH}},
    [IPC_DURATION] = {"DURATION", ON(GUI_TO_CONTEST), {F_SESSION, F_MS}},
};

static const char *const LANGS[] = {"c", "cpp", "python", 0};
static const char *const COMPILES[] = {"OK", "CE", 0};
static const char *const VERDICTS[] = {"AC", "WA", "TLE", "MLE", "RE", "CE", "IE", 0};
static const char *const KINDS[] = {"TLE", "MLE", 0};
static const char *const ROLES[] = {"runner", "checker", "contest", 0};
static const char *const REASONS[] = {"exit", "start", "timeout", "protocol", 0};
static const char *const ACKS[] = {"ACCEPTED", "TOO_LATE", "UNKNOWN", "STOPPED", 0};
static const char *const CLEANUPS[] = {"TERMINATING", "CLEANED", "FAILED", 0};

/* Words and the ipc_msg member that receives each enum field. */
static const struct { const char *const *words; size_t offset; } ENUMS[] = {
    [F_LANG - F_LANG] = {LANGS, offsetof(ipc_msg, lang)},
    [F_COMPILE - F_LANG] = {COMPILES, offsetof(ipc_msg, compile)},
    [F_VERDICT - F_LANG] = {VERDICTS, offsetof(ipc_msg, verdict)},
    [F_KIND - F_LANG] = {KINDS, offsetof(ipc_msg, limit)},
    [F_ROLE - F_LANG] = {ROLES, offsetof(ipc_msg, role)},
    [F_REASON - F_LANG] = {REASONS, offsetof(ipc_msg, reason)},
    [F_ACK - F_LANG] = {ACKS, offsetof(ipc_msg, ack)},
    [F_CLEANUP - F_LANG] = {CLEANUPS, offsetof(ipc_msg, cleanup)},
};

static size_t number_offset(field f) {
    switch (f) {
    case F_TEST: case F_TEST_ANY: return offsetof(ipc_msg, test);
    case F_TL: return offsetof(ipc_msg, tl_ms);
    case F_ML: return offsetof(ipc_msg, ml_kb);
    case F_MS: return offsetof(ipc_msg, ms);
    case F_KB: return offsetof(ipc_msg, kb);
    case F_REAPED: return offsetof(ipc_msg, reaped);
    case F_REMAINING: return offsetof(ipc_msg, remaining);
    case F_PENDING: return offsetof(ipc_msg, pending);
    case F_TOTAL: return offsetof(ipc_msg, total);
    case F_LINE: return offsetof(ipc_msg, line);
    default: return offsetof(ipc_msg, active);
    }
}

typedef struct { const char *s; size_t n; } text;

static int is_word(text t, const char *word) {
    return strlen(word) == t.n && memcmp(t.s, word, t.n) == 0;
}

static int read_u32(text t, uint32_t *out) {
    uint64_t v = 0;
    size_t i;
    if (t.n == 0) return 0;
    for (i = 0; i < t.n; i++) {
        if (t.s[i] < '0' || t.s[i] > '9') return 0;
        v = v * 10 + (uint64_t)(t.s[i] - '0');
        if (v > UINT32_MAX) return 0;
    }
    *out = (uint32_t)v;
    return 1;
}

static int read_token(text t, char *out) {
    size_t i;
    if (t.n != IPC_TOKEN_LEN) return 0;
    for (i = 0; i < t.n; i++)
        if (!((t.s[i] >= '0' && t.s[i] <= '9') || (t.s[i] >= 'a' && t.s[i] <= 'f'))) return 0;
    memcpy(out, t.s, t.n);
    out[t.n] = '\0';
    return 1;
}

static int read_exit(text t, ipc_msg *m) {
    text num = t;
    if (is_word(t, "TLE")) m->exit_kind = IPC_EXIT_TLE;
    else if (is_word(t, "MLE")) m->exit_kind = IPC_EXIT_MLE;
    else if (is_word(t, "IE")) m->exit_kind = IPC_EXIT_IE;
    else if (m->op == IPC_CUSTOM_RESULT && is_word(t, "OLE")) m->exit_kind = IPC_EXIT_OLE;
    else if (t.n > 5 && memcmp(t.s, "EXIT:", 5) == 0) {
        num.s += 5, num.n -= 5;
        m->exit_kind = IPC_EXIT_CODE;
        return read_u32(num, &m->exit_value) && m->exit_value <= 255;
    } else if (t.n > 4 && memcmp(t.s, "SIG:", 4) == 0) {
        num.s += 4, num.n -= 4;
        m->exit_kind = IPC_EXIT_SIGNAL;
        return read_u32(num, &m->exit_value) && m->exit_value >= 1 && m->exit_value <= 64;
    } else
        return 0;
    return 1;
}

/* Under ROOT, safe characters, no empty/./.. segment, and under `dir` (+ id) if given. */
static int path_ok(text t, const char *dir, const char *id) {
    char prefix[sizeof ROOT + 8 + IPC_TOKEN_LEN + 2];
    size_t i, start = sizeof ROOT - 1, plen;
    if (t.n <= start || memcmp(t.s, ROOT, start) != 0) return 0;
    for (i = start; i <= t.n; i++) {
        char c = i < t.n ? t.s[i] : '/';
        if (c == '/') {
            size_t n = i - start;
            if (n == 0 || (n == 1 && t.s[start] == '.') ||
                (n == 2 && t.s[start] == '.' && t.s[start + 1] == '.'))
                return 0;
            start = i + 1;
        } else if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                     (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-'))
            return 0;
    }
    if (!dir) return 1;
    plen = (size_t)snprintf(prefix, sizeof prefix, ROOT "%s/%s%s", dir, id, id[0] ? "/" : "");
    return t.n > plen && memcmp(t.s, prefix, plen) == 0;
}

static ipc_err read_path(field f, text t, ipc_msg *m) {
    char *dst = f == F_CIN ? m->path2 : m->path;
    int ok;
    memcpy(dst, t.s, t.n); /* t.n < IPC_MAX_FRAME: bounded by the line length */
    dst[t.n] = '\0';
    if (f == F_BIN && m->compile == IPC_COMPILE_CE) ok = is_word(t, "-");
    else if (f == F_OUT && is_word(t, "-")) ok = 1;
    else if (f == F_SRC) ok = path_ok(t, "stage", m->id);
    else if (f == F_IN) ok = path_ok(t, "tests", "");
    else if (f == F_CSRC || f == F_CIN) ok = path_ok(t, 0, "");
    else ok = path_ok(t, "run", m->id);
    return ok ? IPC_OK : IPC_ERR_PATH;
}

static ipc_err read_field(field f, text t, ipc_channel ch, ipc_msg *m) {
    int i;
    uint32_t v;
    switch (f) {
    case F_ID: return read_token(t, m->id) ? IPC_OK : IPC_ERR_VALUE;
    case F_SESSION: return read_token(t, m->session) ? IPC_OK : IPC_ERR_VALUE;
    case F_REQUEST: return read_token(t, m->request) ? IPC_OK : IPC_ERR_VALUE;
    case F_LANG: case F_COMPILE: case F_VERDICT: case F_KIND:
    case F_ROLE: case F_REASON: case F_ACK: case F_CLEANUP:
        for (i = 0; ENUMS[f - F_LANG].words[i]; i++)
            if (is_word(t, ENUMS[f - F_LANG].words[i])) {
                *(int *)((char *)m + ENUMS[f - F_LANG].offset) = i;
                return IPC_OK;
            }
        return IPC_ERR_VALUE;
    case F_EXIT: return read_exit(t, m) ? IPC_OK : IPC_ERR_VALUE;
    case F_RATIO: {
        const char *slash = memchr(t.s, '/', t.n);
        text a, b;
        if (!slash) return IPC_ERR_VALUE;
        a.s = t.s, a.n = (size_t)(slash - t.s);
        b.s = slash + 1, b.n = t.n - a.n - 1;
        return read_u32(a, &m->passed) && read_u32(b, &m->total) && m->passed <= m->total
                   ? IPC_OK : IPC_ERR_VALUE;
    }
    case F_SRC: case F_BIN: case F_OUT: case F_IN: case F_DIAG: case F_CSRC: case F_CIN:
        return read_path(f, t, m);
    case F_ANYPATH: {
        if (t.n == 0 || t.n >= IPC_MAX_FRAME) return IPC_ERR_PATH;
        for (i = 0; i < (int)t.n; i++) {
            if (t.s[i] == '.' && t.s[i + 1] == '.' &&
                (i == 0 || t.s[i - 1] == '/') &&
                (i + 2 == (int)t.n || t.s[i + 2] == '/'))
                return IPC_ERR_PATH;
        }
        memcpy(m->path, t.s, t.n);
        m->path[t.n] = '\0';
        return IPC_OK;
    }
    case F_KEY: case F_TEAM: {
        char *dst = (f == F_TEAM) ? m->team : m->key;
        if (t.n == 0 || t.n > IPC_KEY_LEN || (f == F_KEY && t.s[0] == '.')) return IPC_ERR_VALUE;
        for (i = 0; i < (int)t.n; i++) {
            char c = t.s[i];
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                  c == '.' || c == '_' || c == '-'))
                return IPC_ERR_VALUE;
        }
        memcpy(dst, t.s, t.n);
        dst[t.n] = '\0';
        return IPC_OK;
    }
    default:
        if (!read_u32(t, &v)) return IPC_ERR_VALUE;
        if ((f == F_TEST || f == F_TL || f == F_ML) && v == 0) return IPC_ERR_VALUE;
        /* LIMIT: a real test on the FIFO, 0 for a custom run on GUI stdout. */
        if (f == F_TEST_ANY && m->op == IPC_LIMIT && (v == 0) != (ch == IPC_RUNNER_TO_GUI))
            return IPC_ERR_VALUE;
        *(uint32_t *)((char *)m + number_offset(f)) = v;
        return IPC_OK;
    }
}

ipc_err ipc_parse(ipc_channel ch, const char *line, size_t len, ipc_msg *out) {
    text part[MAX_FIELDS];
    size_t i, start = 0, parts = 0, expected = 0;
    int op;

    if (len >= IPC_MAX_FRAME) return IPC_ERR_OVERLONG;
    for (i = 0; i < len; i++)
        if (line[i] == '\0' || line[i] == '\r' || line[i] == '\n') return IPC_ERR_BYTE;
    for (i = 0; i <= len; i++) {
        if (i < len && line[i] != '|') continue;
        if (parts == MAX_FIELDS) return IPC_ERR_FIELDS;
        part[parts].s = line + start;
        part[parts].n = i - start;
        parts++;
        start = i + 1;
    }
    for (op = 0; op < IPC_OP_COUNT && !is_word(part[0], OPS[op].name); op++) {}
    if (op == IPC_OP_COUNT) return IPC_ERR_OPCODE;
    if (!(OPS[op].channels & (1u << ch))) return IPC_ERR_CHANNEL;
    while (expected < MAX_FIELDS - 1 && OPS[op].f[expected] != F_END) expected++;
    if (parts != expected + 1) return IPC_ERR_FIELDS;

    memset(out, 0, offsetof(ipc_msg, path)); /* no values left over from the last frame */
    out->path[0] = out->path2[0] = '\0';
    out->op = (ipc_op)op;
    for (i = 0; i < expected; i++) {
        ipc_err e = read_field(OPS[op].f[i], part[i + 1], ch, out);
        if (e != IPC_OK) return e;
    }
    return IPC_OK;
}

/* Appends one field; returns the new length, or `cap` when it does not fit. */
static size_t write_field(field f, const ipc_msg *m, char *buf, size_t n, size_t cap) {
    const char *s = 0, *prefix = "|";
    char num[32];
    int i = 0, v;
    switch (f) {
    case F_ID: s = m->id; break;
    case F_SESSION: s = m->session; break;
    case F_REQUEST: s = m->request; break;
    case F_LANG: case F_COMPILE: case F_VERDICT: case F_KIND:
    case F_ROLE: case F_REASON: case F_ACK: case F_CLEANUP:
        v = *(const int *)((const char *)m + ENUMS[f - F_LANG].offset);
        while (ENUMS[f - F_LANG].words[i] && i != v) i++;
        s = v >= 0 && ENUMS[f - F_LANG].words[i] ? ENUMS[f - F_LANG].words[i] : "?";
        break;
    case F_EXIT:
        if (m->exit_kind == IPC_EXIT_CODE || m->exit_kind == IPC_EXIT_SIGNAL)
            snprintf(num, sizeof num, "%s:%lu", m->exit_kind == IPC_EXIT_CODE ? "EXIT" : "SIG",
                     (unsigned long)m->exit_value);
        else
            snprintf(num, sizeof num, "%s",
                     m->exit_kind == IPC_EXIT_TLE ? "TLE" : m->exit_kind == IPC_EXIT_MLE ? "MLE"
                     : m->exit_kind == IPC_EXIT_IE ? "IE" : m->exit_kind == IPC_EXIT_OLE ? "OLE" : "?");
        s = num;
        break;
    case F_RATIO:
        snprintf(num, sizeof num, "%lu/%lu", (unsigned long)m->passed, (unsigned long)m->total);
        s = num;
        break;
    case F_SRC: case F_BIN: case F_OUT: case F_IN: case F_DIAG: case F_CSRC: case F_ANYPATH: s = m->path; break;
    case F_CIN: s = m->path2; break;
    case F_KEY: s = m->key; break;
    case F_TEAM: s = m->team; break;
    default:
        snprintf(num, sizeof num, "%lu",
                 (unsigned long)*(const uint32_t *)((const char *)m + number_offset(f)));
        s = num;
        break;
    }
    v = snprintf(buf + n, cap - n, "%s%s", prefix, s);
    return v < 0 || (size_t)v >= cap - n ? cap : n + (size_t)v;
}

ipc_err ipc_format(ipc_channel ch, const ipc_msg *m, char *buf, size_t cap, size_t *len) {
    char tmp[IPC_MAX_FRAME + 1];
    ipc_msg check;
    size_t n, i;
    ipc_err e;

    if ((int)m->op < 0 || m->op >= IPC_OP_COUNT) return IPC_ERR_OPCODE;
    n = (size_t)snprintf(tmp, sizeof tmp, "%s", OPS[m->op].name);
    for (i = 0; i < MAX_FIELDS - 1 && OPS[m->op].f[i] != F_END; i++) {
        n = write_field(OPS[m->op].f[i], m, tmp, n, sizeof tmp);
        if (n >= sizeof tmp) return IPC_ERR_OVERLONG;
    }
    e = ipc_parse(ch, tmp, n, &check);
    if (e != IPC_OK) return e;
    if (n + 1 > cap) return IPC_ERR_SPACE;
    memcpy(buf, tmp, n);
    buf[n] = '\n';
    *len = n + 1;
    return IPC_OK;
}
