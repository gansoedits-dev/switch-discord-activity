// Current sys-tune track (empty if sys-tune isn't running or is paused).
// IPC layout taken from sys-tune's ipc/tune.c and ipc_cmd.h.
#pragma once
#include <switch.h>
#include <string>

static inline std::string sysTuneTrack() {
    Handle h = 0;
    if (R_FAILED(svcConnectToNamedPort(&h, "tune")))
        return "";
    Service srv;
    serviceCreate(&srv, h);

    std::string title;
    u8 playing = 0;
    if (R_SUCCEEDED(serviceDispatchOut(&srv, 0, playing)) && (playing & 1)) {
        static char path[FS_MAX_PATH];
        struct { u32 sample_rate, current_frame, total_frames; } stats;
        path[0] = '\0';
        Result rc = serviceDispatchOut(&srv, 32, stats,
            .buffer_attrs = { SfBufferAttr_Out | SfBufferAttr_HipcMapAlias },
            .buffers = { { path, sizeof(path) } });
        if (R_SUCCEEDED(rc)) {
            path[sizeof(path) - 1] = '\0';
            title = path;
            title = title.substr(title.find_last_of('/') + 1);   // file name
            size_t dot = title.find_last_of('.');
            if (dot != std::string::npos && dot > 0)
                title.erase(dot);                                // extension
        }
    }
    // sys-tune only accepts 2 sessions and its overlay uses one: don't hold it
    serviceClose(&srv);
    return title;
}
