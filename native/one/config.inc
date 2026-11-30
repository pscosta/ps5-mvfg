/* config.inc (included by ps5fg.c) - runtime configuration from /data/ps5-fg/config.ini + Base PS5/Pro auto-detection.
 *
 * Creates /data/ps5-fg/config.ini with documented defaults if absent, detects Base PS5 vs PS5 Pro via
 * sceKernelGetDirectMemorySize(), checks whether /data/ps5-lsfg/Lossless.dll matches 3.2.2.0, resolves `auto`
 * defaults safely, syncs live /data/ps5-fg-* flag directories, and exposes m2inj_cfg_* getters to part_m2inj.c.
 */
#include <ctype.h>
#include <sys/stat.h>

int64_t sceKernelGetDirectMemorySize(void);

#define CFG_DIR "/data/ps5-fg"
#define CFG_PATH "/data/ps5-fg/config.ini"
#define CFG_DLL_PATH "/data/ps5-lsfg/Lossless.dll"
#define CFG_DLL_SIZE 7521280ull
#define CFG_DLL_FNV 0xf472bfac9b8e3813ull /* Lossless Scaling 3.2.2.0 */

enum {
    CFG_ENG_AUTO = 0,
    CFG_ENG_MVFG_ONLY = 1,
    CFG_ENG_MVFG = 2,
    CFG_ENG_LSFG = 3,
};

enum {
    CFG_FPS_NONE = 0,
    CFG_FPS_40 = 1,
    CFG_FPS_60 = 2,
    CFG_FPS_120 = 3,
};

struct fg_config {
    int engine;
    int pssr_off;             /* -1 auto (on), 0 off, 1 on */
    int game_arena_shrink_mb; /* -1 auto (1024 Base, 0 Pro), or 0..2048 */
    int pool_mb;              /* -1 auto (640 MVFG-only/Base, 1024 Pro hybrid), or 512..1536 */
    int min_pool_mb;          /* -1 auto (512 MVFG-only, 768 hybrid), or 512..pool_mb */
    int fps_patch;            /* CFG_FPS_* */
    int close_fix;            /* 0/1 */
    int gens;                 /* -1 auto (2 @ 120Hz, 1 @ 60Hz), 0, 1, 2 */
    int x2;                   /* 0/1 */
    int hdr;                  /* -1 auto, 0 sdr, 1 hdr */
    int hud_mask;             /* 1/0 */
    int stale_detect;         /* 1/0 */
    int cut_detect;           /* 1/0 */
    int nosuspend;            /* 0/1 */
    int nobarrier;            /* 0/1 */
    int flow_scale;           /* 50, 75, 100 */
    int gate;                 /* 0/1 */
    int onecmd;               /* 0/1 */
    int hide_gens;            /* 0/1 */
    int fg_off;               /* 0/1 */
    int nbuf;                 /* -1 auto (4), or 0..4 */
    int mod_mem_type;         /* 0..15 (default 12) */
    int control_mode;         /* 0/1 */

    /* resolved runtime values */
    int64_t dms_bytes;
    int is_base_ps5;
    int dll_present;
    int dll_valid;
    uint64_t dll_size;
    uint64_t dll_fnv;
    int use_mvfg_only;
    uint64_t eff_shrink_mb;
    uint64_t eff_pool_mb;
    uint64_t eff_min_pool_mb;
    uint32_t eff_nbuf;
};

static struct fg_config g_cfg;

static void cfg_defaults(struct fg_config *c) {
    memset(c, 0, sizeof(*c));
    c->engine = CFG_ENG_AUTO;
    c->pssr_off = -1;
    c->game_arena_shrink_mb = -1;
    c->pool_mb = -1;
    c->min_pool_mb = -1;
    c->fps_patch = CFG_FPS_NONE;
    c->close_fix = 0;
    c->gens = -1;
    c->x2 = 0;
    c->hdr = -1;
    c->hud_mask = 1;
    c->stale_detect = 1;
    c->cut_detect = 1;
    c->nosuspend = 0;
    c->nobarrier = 0;
    c->flow_scale = 50;
    c->gate = 0;
    c->onecmd = 0;
    c->hide_gens = 0;
    c->fg_off = 0;
    c->nbuf = -1;
    c->mod_mem_type = 12;
    c->control_mode = 0;
}

static char *cfg_trim(char *s) {
    while (*s && isspace((unsigned char)*s))
        s++;
    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1]))
        s[--n] = '\0';
    return s;
}

static int cfg_ieq(const char *a, const char *b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
            return 0;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static int cfg_parse_bool(const char *v, int def) {
    if (cfg_ieq(v, "1") || cfg_ieq(v, "true") || cfg_ieq(v, "yes") || cfg_ieq(v, "on"))
        return 1;
    if (cfg_ieq(v, "0") || cfg_ieq(v, "false") || cfg_ieq(v, "no") || cfg_ieq(v, "off"))
        return 0;
    return def;
}

static int cfg_parse_int(const char *v, int def) {
    if (cfg_ieq(v, "auto"))
        return -1;
    char *end = NULL;
    long x = strtol(v, &end, 10);
    if (!v[0] || !end || *end != '\0')
        return def;
    return (int)x;
}

static void cfg_write_default_ini(void) {
    (void)mkdir(CFG_DIR, 0777);
    struct stat st;
    if (stat(CFG_PATH, &st) == 0)
        return;
    static const char k_default_ini[] =
        "# ps5-fg configuration (/data/ps5-fg/config.ini)\n"
        "# Values: 'auto' chooses safe defaults for Base PS5 (Fat/Slim) vs PS5 Pro.\n"
        "\n"
        "# engine: auto | mvfg_only | mvfg | lsfg\n"
        "#   auto      -> mvfg_only on Base PS5 or when Lossless.dll 3.2.2.0 is absent; mvfg hybrid on Pro w/ 3.2.2.0\n"
        "#   mvfg_only -> standalone Motion-Vector Frame Gen (no Lossless.dll needed, saves ~450-500 MiB RAM)\n"
        "engine = auto\n"
        "\n"
        "# pssr_off: auto | 1 | 0  (patches PSSR stub at +0x8f67550 to ret 0 early before init; essential on 13.60)\n"
        "pssr_off = auto\n"
        "\n"
        "# game_arena_shrink_mb: auto | 0..2048  (shrinks the 6.08 GiB game pool; auto = 1024 on Base PS5, 0 on Pro)\n"
        "game_arena_shrink_mb = auto\n"
        "\n"
        "# pool_mb / min_pool_mb: auto | 512..1536  (auto = 640/512 in mvfg_only, 1024/768 in hybrid LSFG+MVFG)\n"
        "pool_mb = auto\n"
        "min_pool_mb = auto\n"
        "\n"
        "# fps_patch: none | 40 | 60 | 120  (built-in PPSA38500 01.002.001 unlock/flip-rate patch; keep 'none' if using XML patch)\n"
        "fps_patch = none\n"
        "\n"
        "# close_fix: 0 | 1  (clean game exit patch at +0x65742c0)\n"
        "close_fix = 0\n"
        "\n"
        "# Frame generation ratio is selected from the active PS Patch profile by the payload.\n"
        "# Legacy gens/x2 settings are ignored.\n"
        "\n"
        "# hdr: auto | on | off  (auto-detects 10-bit 2:10:10:10 vs 8-bit buffers)\n"
        "hdr = auto\n"
        "hud_mask = 1\n"
        "stale_detect = 1\n"
        "cut_detect = 1\n"
        "\n"
        "# driver / debug toggles\n"
        "nosuspend = 0\n"
        "nobarrier = 0\n"
        "flow_scale = 50\n"
        "gate = 0\n"
        "onecmd = 0\n"
        "hide_gens = 0\n"
        "fg_off = 0\n"
        "\n"
        "# advanced\n"
        "nbuf = auto\n"
        "mod_mem_type = 12\n"
        "control_mode = 0\n";
    const int fd = open(CFG_PATH, O_WRONLY | O_CREAT | O_EXCL, 0777);
    if (fd >= 0) {
        (void)write(fd, k_default_ini, sizeof(k_default_ini) - 1);
        close(fd);
        out("config: created default %s\n", CFG_PATH);
    }
}

static void cfg_parse_file(struct fg_config *c) {
    const int fd = open(CFG_PATH, O_RDONLY);
    if (fd < 0)
        return;
    char raw[8192];
    ssize_t total = 0, r;
    while (total < (ssize_t)sizeof(raw) - 1 &&
           (r = read(fd, raw + total, sizeof(raw) - 1 - (size_t)total)) > 0)
        total += r;
    close(fd);
    raw[total] = '\0';

    char *p = raw;
    while (*p) {
        char *nl = strchr(p, '\n');
        if (nl)
            *nl = '\0';
        char *hash = strchr(p, '#');
        if (hash)
            *hash = '\0';
        char *semi = strchr(p, ';');
        if (semi)
            *semi = '\0';
        char *eq = strchr(p, '=');
        if (eq) {
            *eq = '\0';
            char *k = cfg_trim(p);
            char *v = cfg_trim(eq + 1);
            if (cfg_ieq(k, "engine")) {
                if (cfg_ieq(v, "auto")) c->engine = CFG_ENG_AUTO;
                else if (cfg_ieq(v, "mvfg_only") || cfg_ieq(v, "mvfg-only")) c->engine = CFG_ENG_MVFG_ONLY;
                else if (cfg_ieq(v, "mvfg")) c->engine = CFG_ENG_MVFG;
                else if (cfg_ieq(v, "lsfg")) c->engine = CFG_ENG_LSFG;
            } else if (cfg_ieq(k, "pssr_off")) {
                c->pssr_off = cfg_ieq(v, "auto") ? -1 : cfg_parse_bool(v, 1);
            } else if (cfg_ieq(k, "game_arena_shrink_mb")) {
                c->game_arena_shrink_mb = cfg_parse_int(v, -1);
            } else if (cfg_ieq(k, "pool_mb")) {
                c->pool_mb = cfg_parse_int(v, -1);
            } else if (cfg_ieq(k, "min_pool_mb")) {
                c->min_pool_mb = cfg_parse_int(v, -1);
            } else if (cfg_ieq(k, "fps_patch")) {
                if (cfg_ieq(v, "40")) c->fps_patch = CFG_FPS_40;
                else if (cfg_ieq(v, "60")) c->fps_patch = CFG_FPS_60;
                else if (cfg_ieq(v, "120")) c->fps_patch = CFG_FPS_120;
                else c->fps_patch = CFG_FPS_NONE;
            } else if (cfg_ieq(k, "close_fix")) {
                c->close_fix = cfg_parse_bool(v, 0);
            } else if (cfg_ieq(k, "gens")) {
                c->gens = cfg_parse_int(v, -1);
            } else if (cfg_ieq(k, "x2")) {
                c->x2 = cfg_parse_bool(v, 0);
            } else if (cfg_ieq(k, "hdr")) {
                c->hdr = cfg_ieq(v, "auto") ? -1 : cfg_parse_bool(v, -1);
            } else if (cfg_ieq(k, "hud_mask")) {
                c->hud_mask = cfg_parse_bool(v, 1);
            } else if (cfg_ieq(k, "stale_detect")) {
                c->stale_detect = cfg_parse_bool(v, 1);
            } else if (cfg_ieq(k, "cut_detect")) {
                c->cut_detect = cfg_parse_bool(v, 1);
            } else if (cfg_ieq(k, "nosuspend")) {
                c->nosuspend = cfg_parse_bool(v, 0);
            } else if (cfg_ieq(k, "nobarrier")) {
                c->nobarrier = cfg_parse_bool(v, 0);
            } else if (cfg_ieq(k, "flow_scale")) {
                const int fs = cfg_parse_int(v, 50);
                c->flow_scale = (fs == 100 || fs == 75) ? fs : 50;
            } else if (cfg_ieq(k, "gate")) {
                c->gate = cfg_parse_bool(v, 0);
            } else if (cfg_ieq(k, "onecmd")) {
                c->onecmd = cfg_parse_bool(v, 0);
            } else if (cfg_ieq(k, "hide_gens")) {
                c->hide_gens = cfg_parse_bool(v, 0);
            } else if (cfg_ieq(k, "fg_off")) {
                c->fg_off = cfg_parse_bool(v, 0);
            } else if (cfg_ieq(k, "nbuf")) {
                c->nbuf = cfg_parse_int(v, -1);
            } else if (cfg_ieq(k, "mod_mem_type")) {
                const int mt = cfg_parse_int(v, 12);
                if (mt >= 0 && mt <= 15)
                    c->mod_mem_type = mt;
            } else if (cfg_ieq(k, "control_mode")) {
                c->control_mode = cfg_parse_bool(v, 0);
            }
        }
        if (!nl)
            break;
        p = nl + 1;
    }
}

static void probe_lossless_dll(struct fg_config *c) {
    c->dll_present = 0;
    c->dll_valid = 0;
    c->dll_size = 0;
    c->dll_fnv = 0;
    const int fd = open(CFG_DLL_PATH, O_RDONLY);
    if (fd < 0)
        return;
    c->dll_present = 1;
    static uint8_t buf[1 << 16];
    uint64_t h = 0xcbf29ce484222325ull, size = 0;
    ssize_t n;
    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        size += (uint64_t)n;
        for (ssize_t i = 0; i < n; i++)
            h = (h ^ buf[i]) * 0x100000001b3ull;
    }
    close(fd);
    c->dll_size = size;
    c->dll_fnv = h;
    c->dll_valid = (size == CFG_DLL_SIZE && h == CFG_DLL_FNV);
}

static void sync_flag_dir(const char *path, int enable) {
    if (enable) {
        (void)mkdir(path, 0777);
    } else {
        (void)rmdir(path);
        (void)unlink(path);
    }
}

static void config_load_and_apply(void) {
    cfg_defaults(&g_cfg);
    cfg_write_default_ini();
    cfg_parse_file(&g_cfg);

    g_cfg.dms_bytes = sceKernelGetDirectMemorySize();
    g_cfg.is_base_ps5 = (g_cfg.dms_bytes <= 0 || g_cfg.dms_bytes < (INT64_C(13) << 30)) ? 1 : 0;
    probe_lossless_dll(&g_cfg);

    if (g_cfg.engine == CFG_ENG_MVFG_ONLY)
        g_cfg.use_mvfg_only = 1;
    else if (g_cfg.engine == CFG_ENG_AUTO)
        g_cfg.use_mvfg_only = (g_cfg.is_base_ps5 || !g_cfg.dll_valid) ? 1 : 0;
    else
        g_cfg.use_mvfg_only = (!g_cfg.dll_valid && g_cfg.engine != CFG_ENG_LSFG) ? 1 : 0;

    if (g_cfg.game_arena_shrink_mb >= 0) {
        int s = g_cfg.game_arena_shrink_mb;
        if (s > 2048) s = 2048;
        g_cfg.eff_shrink_mb = (uint64_t)s;
    } else {
        g_cfg.eff_shrink_mb = g_cfg.is_base_ps5 ? 1024u : 0u;
    }

    int p = g_cfg.pool_mb;
    if (p <= 0)
        p = (g_cfg.use_mvfg_only || g_cfg.is_base_ps5) ? 640 : 1024;
    if (p < 512) p = 512;
    if (p > 1536) p = 1536;
    g_cfg.eff_pool_mb = (uint64_t)p;

    int mp = g_cfg.min_pool_mb;
    if (mp <= 0)
        mp = g_cfg.use_mvfg_only ? 512 : 768;
    if (mp < 512) mp = 512;
    if (mp > p) mp = p;
    g_cfg.eff_min_pool_mb = (uint64_t)mp;

    if (g_cfg.control_mode)
        g_cfg.eff_nbuf = 0;
    else if (g_cfg.nbuf >= 0)
        g_cfg.eff_nbuf = (uint32_t)(g_cfg.nbuf > 4 ? 4 : g_cfg.nbuf);
    else
        g_cfg.eff_nbuf = 4;

    /* sync all /data/ps5-fg-* live switches read by the resident module */
    sync_flag_dir("/data/ps5-fg-mvfgonly", g_cfg.use_mvfg_only);
    sync_flag_dir("/data/ps5-fg-force-lsfg", g_cfg.engine == CFG_ENG_LSFG);
    sync_flag_dir("/data/ps5-fg-mvfg", g_cfg.use_mvfg_only || g_cfg.engine == CFG_ENG_MVFG);
    sync_flag_dir("/data/ps5-fg-hdr", g_cfg.hdr == 1);
    sync_flag_dir("/data/ps5-fg-sdr", g_cfg.hdr == 0);
    sync_flag_dir("/data/ps5-fg-nohudmask", g_cfg.hud_mask == 0);
    sync_flag_dir("/data/ps5-fg-nostale", g_cfg.stale_detect == 0);
    sync_flag_dir("/data/ps5-fg-nocut", g_cfg.cut_detect == 0);
    sync_flag_dir("/data/ps5-fg-nosuspend", g_cfg.nosuspend != 0);
    sync_flag_dir("/data/ps5-fg-nobarrier", g_cfg.nobarrier != 0);
    sync_flag_dir("/data/ps5-fg-flow75", g_cfg.flow_scale == 75);
    sync_flag_dir("/data/ps5-fg-flow100", g_cfg.flow_scale == 100);
    sync_flag_dir("/data/ps5-fg-gate", g_cfg.gate != 0);
    sync_flag_dir("/data/ps5-fg-onecmd", g_cfg.onecmd != 0);
    sync_flag_dir("/data/ps5-fg-hidegens", g_cfg.hide_gens != 0);
    sync_flag_dir("/data/ps5-fg-off", g_cfg.fg_off != 0);

    const char *fps_str = g_cfg.fps_patch == CFG_FPS_40 ? "40"
                        : g_cfg.fps_patch == CFG_FPS_60 ? "60"
                        : g_cfg.fps_patch == CFG_FPS_120 ? "120" : "none";
    out("config: console=%s (dms=%lld MiB), engine=%s (dll_3220=%s), shrink=%lu MiB, pool=%lu/%lu MiB, "
        "pssr_off=%s, fps_patch=%s, close_fix=%d, nbuf=%u, mem_type=%d\n",
        g_cfg.is_base_ps5 ? "Base PS5" : "PS5 Pro", (long long)(g_cfg.dms_bytes >> 20),
        g_cfg.use_mvfg_only ? "MVFG-only" : (g_cfg.engine == CFG_ENG_LSFG ? "LSFG" : "MVFG+LSFG hybrid"),
        g_cfg.dll_valid ? "ok" : (g_cfg.dll_present ? "wrong-version" : "absent"),
        (unsigned long)g_cfg.eff_shrink_mb, (unsigned long)g_cfg.eff_pool_mb,
        (unsigned long)g_cfg.eff_min_pool_mb, g_cfg.pssr_off == 0 ? "off" : "on",
        fps_str, g_cfg.close_fix, (unsigned)g_cfg.eff_nbuf, g_cfg.mod_mem_type);
}

/* M2INJ_CONFIG getters referenced by part_m2inj.c */
uint32_t m2inj_cfg_nbuf(void) { return g_cfg.eff_nbuf; }
uint32_t m2inj_cfg_mod_mem_type(void) { return (uint32_t)g_cfg.mod_mem_type; }
uint64_t m2inj_cfg_pool_bytes(void) { return g_cfg.eff_pool_mb << 20; }
uint64_t m2inj_cfg_min_pool_bytes(void) { return g_cfg.eff_min_pool_mb << 20; }
int m2inj_cfg_no_late_alloc(void) { return g_cfg.control_mode ? 1 : 0; }
