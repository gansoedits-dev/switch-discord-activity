// Current sys-tune track (empty if sys-tune isn't running or is paused).
// IPC layout taken from sys-tune's ipc/tune.c and ipc_cmd.h.
#pragma once
#include <switch.h>
#include <string>

struct SysTune { std::string path; u32 pos = 0, dur = 0; };   // empty path: not playing

static inline SysTune sysTune() {
    SysTune out;
    Handle h = 0;
    if (R_FAILED(svcConnectToNamedPort(&h, "tune")))
        return out;
    Service srv;
    serviceCreate(&srv, h);
    u8 playing = 0;
    if (R_SUCCEEDED(serviceDispatchOut(&srv, 0, playing)) && (playing & 1)) {
        static char path[FS_MAX_PATH];
        struct { u32 rate, frame, total; } st = {};
        path[0] = '\0';
        Result rc = serviceDispatchOut(&srv, 32, st,
            .buffer_attrs = { SfBufferAttr_Out | SfBufferAttr_HipcMapAlias },
            .buffers = { { path, sizeof(path) } });
        if (R_SUCCEEDED(rc)) {
            path[sizeof(path) - 1] = '\0';
            out.path = path;
            if (st.rate) { out.pos = st.frame / st.rate; out.dur = st.total / st.rate; }
        }
    }
    // sys-tune only accepts 2 sessions and its overlay uses one: don't hold it
    serviceClose(&srv);
    return out;
}
