// sdkharness.c — dlopen libmojo_sdk.dylib and drive the host C ABI.
// Stage 1: load the library and resolve every mojo_sdk_* symbol, proving the
// SDK is usable stand-alone. Later stages will actually call the host API.
//
// Build:  clang -o sdkharness src/sdkharness.c
// Run:    ./sdkharness /path/to/WeChatAppEx.app
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/wait.h>
#include <signal.h>
static void alrm(int x){(void)x; fprintf(stderr,"[SDK] connect_named ALARM (blocked >12s)\n"); _exit(99);}

static const char *kSyms[] = {
    "mojo_sdk_runtime_connect",
    "mojo_sdk_runtime_is_connected",
    "mojo_sdk_runtime_send_event",
    "mojo_sdk_runtime_send_event_v2",
    "mojo_sdk_runtime_shutdown",
    "mojo_sdk_host_prepare_named",
    "mojo_sdk_host_named_channel_argument",
    "mojo_sdk_host_connect_named",
    "mojo_sdk_host_is_connected",
    "mojo_sdk_host_launch",
    "mojo_sdk_host_request",
    "mojo_sdk_host_request_v2",
    "mojo_sdk_host_shutdown",
    "mojo_sdk_platform_handle_init",
    "mojo_sdk_platform_handle_close",
    "mojo_sdk_platform_handle_release",
    "mojo_sdk_received_message_take_handle",
    "mojo_sdk_received_message_free",
    "mojo_sdk_general_reply_free",
    "mojo_sdk_general_reply_v2_free",
};

int main(int argc, char **argv) {
    setvbuf(stderr, NULL, _IONBF, 0);   // unbuffered: no output lost if killed
    if (argc < 2) { fprintf(stderr, "usage: %s /path/to/WeChatAppEx.app\n", argv[0]); return 2; }
    char path[4096];
    snprintf(path, sizeof path, "%s/Contents/Frameworks/libmojo_sdk.dylib", argv[1]);

    void *h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!h) { fprintf(stderr, "[SDK] dlopen failed: %s\n", dlerror()); return 1; }
    fprintf(stderr, "[SDK] dlopen OK: %s\n", path);

    int missing = 0;
    for (size_t i = 0; i < sizeof(kSyms)/sizeof(kSyms[0]); i++) {
        void *p = dlsym(h, kSyms[i]);
        fprintf(stderr, "  %-40s %s\n", kSyms[i], p ? "resolved" : "MISSING");
        if (!p) missing++;
    }
    fprintf(stderr, "[SDK] %zu symbols, %d missing\n",
            sizeof(kSyms)/sizeof(kSyms[0]), missing);
    if (missing) return 3;

    // ---- Stage 2: actually call the host API (fork-guarded) ----
    typedef void* (*prepare_fn)(const char*, void*);
    typedef const char* (*chanarg_fn)(void*);
    typedef int (*isconn_fn)(void*);
    typedef int (*connect_fn)(void*);
    prepare_fn prepare_named = (prepare_fn)dlsym(h, "mojo_sdk_host_prepare_named");
    chanarg_fn chan_arg = (chanarg_fn)dlsym(h, "mojo_sdk_host_named_channel_argument");
    isconn_fn is_connected = (isconn_fn)dlsym(h, "mojo_sdk_host_is_connected");
    connect_fn connect_named = (connect_fn)dlsym(h, "mojo_sdk_host_connect_named");

    // ---- Stage 4: host_launch (self-spawning rendezvous launcher) ----
    typedef void* (*launch_fn)(const char*, void*);
    launch_fn host_launch = (launch_fn)dlsym(h, "mojo_sdk_host_launch");
    char enginePath0[4096];
    snprintf(enginePath0, sizeof enginePath0, "%s/Contents/MacOS/WeChatAppEx", argv[1]);
    // Let any SDK-spawned child inherit the bootstrap tracer.
    setenv("DYLD_INSERT_LIBRARIES",
           "/private/tmp/claude-501/s/326424324263/scratchpad/mojo-parent/machprobe.dylib", 1);
    // Direct-launch: host_launch fails only because it builds a FRESH handle whose runtime
    // (+0xf8) is never created (0x5120, the launch, only READS +0xf8). prepare_named produces
    // a handle WITH a live runtime at +0xf8, so call the internal launcher 0x5120 directly on
    // prepare_named's handle, reusing its runtime. (All in our own process; address computed
    // from the exported host_launch symbol minus its known file offset 0x4dfc.)
    if (getenv("USE_DIRECT")) {
        signal(SIGALRM, alrm);
        prepare_fn prepare_named2 = (prepare_fn)dlsym(h, "mojo_sdk_host_prepare_named");
        isconn_fn  is_conn2       = (isconn_fn)dlsym(h, "mojo_sdk_host_is_connected");
        struct { uint32_t size; uint8_t rest[36]; } pp; memset(&pp,0,sizeof pp); pp.size=sizeof pp;
        void *ph = prepare_named2("5A4RE8SF68.com.tencent.xinWeChat", &pp);
        uint64_t rt = ph ? *(uint64_t *)((uint8_t *)ph + 0xf8) : 0;
        fprintf(stderr, "[SDK] DIRECT: prepare_named -> handle=%p runtime(+0xf8)=0x%llx\n",
                ph, (unsigned long long)rt);
        uintptr_t base = (uintptr_t)host_launch - 0x4dfc;
        typedef int (*launch0x5120_fn)(void *handle, const char *cfg);
        launch0x5120_fn launch5120 = (launch0x5120_fn)(base + 0x5120);
        const char *dcfg = (argc >= 3) ? argv[2] : "5A4RE8SF68.com.tencent.xinWeChat";
        fprintf(stderr, "[SDK] DIRECT: base=0x%lx calling 0x5120(handle, cfg=\"%s\")\n", base, dcfg);
        alarm(10);
        int lr = launch5120(ph, dcfg);
        alarm(0);
        fprintf(stderr, "[SDK] DIRECT: 0x5120 -> %d (bit0=%d success)\n", lr, lr & 1);
        for (int i = 0; i < 24; i++) {
            fprintf(stderr, "[SDK] DIRECT t=%.1fs is_connected=%d\n", i * 0.5, is_conn2(ph));
            usleep(500000);
        }
        return 0;
    }

    if (getenv("USE_LAUNCH")) {
        struct { uint32_t size; uint8_t rest[36]; } lp; memset(&lp,0,sizeof lp); lp.size=sizeof lp;
        const char *lcfg = (argc >= 3) ? argv[2] : enginePath0;
        // host_launch and prepare_named share the type-0 singleton (both call the
        // get-or-create with arg0=0). prepare_named is known to build it successfully,
        // so prime the singleton with prepare_named first, then host_launch reuses it.
        if (getenv("PRIME")) {
            prepare_fn prepare_named2 = (prepare_fn)dlsym(h, "mojo_sdk_host_prepare_named");
            struct { uint32_t size; uint8_t rest[36]; } pp; memset(&pp,0,sizeof pp); pp.size=sizeof pp;
            void *ph = prepare_named2("5A4RE8SF68.com.tencent.xinWeChat", &pp);
            fprintf(stderr, "[SDK] PRIME prepare_named -> %p (singleton built)\n", ph);
        }
        fprintf(stderr, "[SDK] Stage4: host_launch(cfg=\"%s\")...\n", lcfg);
        void *lh = host_launch(lcfg, &lp);
        fprintf(stderr, "[SDK] host_launch -> handle=%p\n", lh);
        // If malloccap is loaded, inspect the (leaked) 0x220 handle(s) host_launch built.
        extern void *g_h220[] __attribute__((weak));
        extern int g_h220_n __attribute__((weak));
        if (&g_h220_n && g_h220_n > 0) {
            int cnt = g_h220_n < 64 ? g_h220_n : 64;
            fprintf(stderr, "[SDK] malloccap saw %d x 0x220 handle(s)\n", g_h220_n);
            for (int i = 0; i < cnt; i++) {
                uint8_t *H = (uint8_t *)g_h220[i];
                if (!H) continue;
                uint64_t rt; memcpy(&rt, H + 0xf8, 8);
                uint8_t st150 = H[0x150];
                uint32_t st30; memcpy(&st30, H + 0x30, 4);
                fprintf(stderr, "[SDK]   handle[%d]=%p  +0x30=%u  +0xf8(runtime)=0x%llx  +0x150=%u\n",
                        i, (void *)H, st30, (unsigned long long)rt, st150);
            }
        }
        for (int i = 0; i < 20 && lh; i++) {
            int ic = is_connected(lh);
            fprintf(stderr, "[SDK] t=%ds is_connected=%d\n", i/2, ic);
            if (ic) break;
            usleep(500000);
        }
        sleep(1);
        return 0;
    }

    const char *cfg = (argc >= 3) ? argv[2] : "5A4RE8SF68.com.tencent.xinWeChat";
    struct { uint32_t size; uint8_t rest[36]; } params;
    memset(&params, 0, sizeof params);
    params.size = sizeof params;
    void *handle = prepare_named(cfg, &params);
    fprintf(stderr, "[SDK] prepare_named -> handle=%p\n", handle);
    if (!handle) return 4;
    const char *arg = chan_arg(handle);
    fprintf(stderr, "[SDK] channel arg: %s\n", arg ? arg : "(null)");
    fprintf(stderr, "[SDK] is_connected (pre-spawn) = %d\n", is_connected(handle));

    // Spawn the engine with the named-pipe arg + minimal root args (the engine
    // booted stand-alone earlier with the full re-signed bundle).
    char enginePath[4096];
    snprintf(enginePath, sizeof enginePath, "%s/Contents/MacOS/WeChatAppEx", argv[1]);
    char tmpRoot[] = "/tmp/wmpf_root_XXXXXX"; mkdtemp(tmpRoot);
    char rootArg[4096]; snprintf(rootArg, sizeof rootArg, "--wmpf_root_dir=%s", tmpRoot);
    // Launch the engine as a genuine --type=utility NON-broker child so it connects
    // to the SDK's named channel (broker) and the SDK replies ConnectFromBrokerToNonBroker,
    // which mojocap.dylib captures.
    char *eargv[] = {
        enginePath,
        "--log-level=2", "--lang=en", "--product-id=1002",
        "--instance-index=0",
        "--bundle-id=5A4RE8SF68.com.tencent.xinWeChat",
        rootArg,
        "--disable-mojo-broker",
        "--type=utility",
        "--utility-sub-type=network.mojom.NetworkService",
        "--service-sandbox-type=none",
        (char*)arg,            // --mojo-named-platform-channel-pipe=...
        NULL,
    };
    pid_t epid = fork();
    if (epid == 0) {
        // Trace the engine's bootstrap activity: does it look up our named channel?
        setenv("DYLD_INSERT_LIBRARIES",
               "/private/tmp/claude-501/s/326424324263/scratchpad/mojo-parent/machprobe.dylib", 1);
        freopen("/tmp/engine_trace.txt", "w", stderr);
        execv(enginePath, eargv); _exit(127);
    }
    fprintf(stderr, "[SDK] spawned engine pid=%d with named pipe\n", epid);

    // Poll + retry connect_named, giving the engine time to start and look up the
    // bootstrap name. Each call alarm-bounded so a block is visible.
    signal(SIGALRM, alrm);
    int connected = 0;
    for (int i = 0; i < 20; i++) {
        alarm(8);
        int rc = connect_named(handle);
        alarm(0);
        int ic = is_connected(handle);
        fprintf(stderr, "[SDK] try %d: connect_named -> %d; is_connected=%d\n", i, rc, ic);
        if (ic) { connected = 1; break; }
        usleep(300000);
    }

    // On a live connection, probe the WMPF request surface via host_request (JSON).
    // Request layout (reversed): {u64 field0 @0x0; const char* json @0x8; u32 len @0x10}.
    // Reply (reversed): {u32 tag @0x0; ...; const char* body @0x10; u32 body_len @0x18}.
    if (connected) {
        typedef int (*req_fn)(void *, void *, void *);
        req_fn host_request = (req_fn)dlsym(h, "mojo_sdk_host_request");
        fprintf(stderr, "[SDK] CONNECTED. host_request=%p — probing WMPF surface\n",
                (void *)host_request);

        // Direct-invoke the internal launcher 0x5120 on the LIVE connected handle
        // (its runtime+0xf8 is set AND it has a peer), reusing host_launch's launch path
        // without host_launch's fresh-handle-with-null-runtime bug.
        if (getenv("DIRECT5120")) {
            uint64_t rt = *(uint64_t *)((uint8_t *)handle + 0xf8);
            uintptr_t base = (uintptr_t)host_launch - 0x4dfc;
            typedef int (*launch0x5120_fn)(void *, const char *);
            launch0x5120_fn launch5120 = (launch0x5120_fn)(base + 0x5120);
            const char *dcfg = getenv("DCFG") ? getenv("DCFG") : "wxde8ac0a21135c07d";
            fprintf(stderr, "[SDK] DIRECT5120 on live handle (runtime=0x%llx) cfg=\"%s\"\n",
                    (unsigned long long)rt, dcfg);
            alarm(10);
            int lr = launch5120(handle, dcfg);
            alarm(0);
            fprintf(stderr, "[SDK] DIRECT5120 0x5120 -> %d (bit0=%d)\n", lr, lr & 1);
        }
        if (host_request) {
            const char *probes[] = {
                "{\"name\":\"wmpf.AppletAgentRuntimeLaunchConfig\"}",
                "{\"interface\":\"wmpf.LaunchConfig\",\"method\":\"LaunchApplet\"}",
                "{}",
            };
            // Reply is filled ASYNCHRONOUSLY by the runtime, so the buffer must stay
            // live and be polled (a stack buffer reused per iteration would be clobbered).
            static uint8_t reply[3][256];
            memset(reply, 0, sizeof reply);
            for (int k = 0; k < 3; k++) {
                struct { uint64_t f0; const char *json; uint32_t len; uint8_t pad[44]; } rq;
                memset(&rq, 0, sizeof rq);
                rq.json = probes[k]; rq.len = (uint32_t)strlen(probes[k]);
                alarm(6);
                int rr = host_request(handle, &rq, reply[k]);
                alarm(0);
                fprintf(stderr, "[SDK] probe %d submitted rc=%d\n", k, rr);
            }
            // Poll all reply buffers for ~4s waiting for the async fill.
            for (int w = 0; w < 20; w++) {
                usleep(200000);
                for (int k = 0; k < 3; k++) {
                    uint32_t tag; memcpy(&tag, reply[k], 4);
                    const char *body; memcpy(&body, reply[k] + 0x10, 8);
                    uint32_t blen; memcpy(&blen, reply[k] + 0x18, 4);
                    if (tag != 0 || body != NULL) {
                        fprintf(stderr, "[SDK] reply[%d] @%.1fs tag=%u body=%p blen=%u\n",
                                k, w * 0.2, tag, (void *)body, blen);
                        if (body && blen > 0 && blen < 8192)
                            fprintf(stderr, "[SDK]   body: %.*s\n", (int)blen, body);
                        memset(reply[k], 0, 256);   // mark reported
                    }
                }
            }
        }
    }
    kill(epid, SIGKILL); int st; waitpid(epid, &st, 0);
    fprintf(stderr, "[SDK] engine reaped status=0x%x\n", st);
    fprintf(stderr, "[SDK] --- engine bootstrap trace (grep mojo_sdk) ---\n");
    return 0;
}
