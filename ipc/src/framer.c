#include "sharunner/ipc.h"

void ipc_framer_init(ipc_framer *f) {
    f->len = 0;
    f->discarding = 0;
}

void ipc_framer_feed(ipc_framer *f, const char *data, size_t n, ipc_line_fn cb, void *ctx) {
    size_t i;
    for (i = 0; i < n; i++) {
        if (data[i] == '\n') {
            if (!f->discarding) cb(ctx, IPC_OK, f->buf, f->len);
            ipc_framer_init(f);
        } else if (f->discarding) {
            continue;
        } else if (f->len == IPC_MAX_FRAME - 1) { /* no room left for the LF */
            f->discarding = 1;
            cb(ctx, IPC_ERR_OVERLONG, 0, 0);
        } else {
            f->buf[f->len++] = data[i];
        }
    }
}
