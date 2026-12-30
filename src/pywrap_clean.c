#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <errno.h>
#include <zlib.h>
#include <stdlib.h>
#include <stdio.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <link.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <elf.h>
#include <android/log.h>

extern const unsigned char _binary_mfblob_bin_start[];
extern const unsigned char _binary_mfblob_bin_end[];

typedef struct { int type; const char *func; const char *err_msg; int exitcode; } PyStatusWrap;
typedef PyStatusWrap (*InitFn)(const void *);
static InitFn orig_InitFromConfig = NULL;
static void* (*orig_PyRun_StringFlags)(const char*, int, void*, void*, void*) = NULL;
static int (*s_SimpleString)(const char*, void*) = NULL;
static int (*real_eglChooseConfig)(void*, const int*, void**, int, int*) = NULL;
static int (*real_eglGetConfigs)(void*, void**, int, int*) = NULL;
static int (*real_eglGetConfigAttrib)(void*, void*, int, int*) = NULL;

extern int fix_app_dirs_paths(void);

static void logmsg(const char *msg) {
    __android_log_print(ANDROID_LOG_INFO, "pywrap", "%s", msg);
}

static void mkdirs_for(char *fullpath) {
    for (char *p = fullpath + 1; *p; p++) {
        if (*p == '/') { *p = 0; mkdir(fullpath, 0755); *p = '/'; }
    }
}

static void unpack_modfix_if_needed(void) {
    const char *marker = "/data/user/0/org.freecad.android/files/.modfix26-v3";
    if (access(marker, F_OK) == 0) return;

    size_t comp_len = (size_t)(_binary_mfblob_bin_end - _binary_mfblob_bin_start);
    if (comp_len < 18) return;
    const unsigned char *p = _binary_mfblob_bin_start + comp_len - 4;
    size_t raw_cap = ((size_t)p[0] | ((size_t)p[1] << 8) | ((size_t)p[2] << 16) | ((size_t)p[3] << 24));
    if (raw_cap < 1024) return;
    unsigned char *raw = (unsigned char *)malloc(raw_cap);
    if (!raw) return;

    z_stream zs; memset(&zs, 0, sizeof(zs));
    zs.next_in = (Bytef *)_binary_mfblob_bin_start; zs.avail_in = (uInt)comp_len;
    zs.next_out = raw; zs.avail_out = (uInt)raw_cap;
    int zr = inflateInit2(&zs, 16 + MAX_WBITS);
    if (zr != Z_OK) { free(raw); return; }
    zr = inflate(&zs, Z_FINISH);
    unsigned long total_out = zs.total_out;
    inflateEnd(&zs);
    if (zr != Z_STREAM_END) { free(raw); logmsg("modfix inflate failed"); return; }

    const char *base = "/data/user/0/org.freecad.android/files/";
    size_t nfiles = 0;
    for (size_t off = 0; off + 512 <= total_out; ) {
        const unsigned char *blk = raw + off;
        int allzero = 1;
        for (int i = 0; i < 512; i++) if (blk[i]) { allzero = 0; break; }
        if (allzero) break;
        char name[101] = {0}, prefix[156] = {0};
        memcpy(name, blk, 100); memcpy(prefix, blk + 345, 155);
        char arc[500];
        if (prefix[0]) snprintf(arc, sizeof(arc), "%s/%s", prefix, name);
        else snprintf(arc, sizeof(arc), "%s", name);
        size_t sz = 0;
        for (int i = 124; i < 136 && blk[i]; i++) {
            if (blk[i] >= '0' && blk[i] <= '7') sz = sz * 8 + (size_t)(blk[i] - '0');
        }
        char typeflag = (char)blk[156];
        if (strstr(arc, "..") == NULL) {
            char full[700];
            snprintf(full, sizeof(full), "%s%s", base, arc);
            size_t alen = strlen(arc);
            if (typeflag == '5' || (alen > 0 && arc[alen-1] == '/')) {
                mkdirs_for(full); mkdir(full, 0755);
            } else if (typeflag == '0' || typeflag == 0) {
                mkdirs_for(full);
                int fd = open(full, O_WRONLY | O_CREAT | O_TRUNC, 0644);
                if (fd >= 0) {
                    size_t woff = 0;
                    while (woff < sz) {
                        ssize_t w = write(fd, raw + off + 512 + woff, sz - woff);
                        if (w <= 0) break;
                        woff += (size_t)w;
                    }
                    close(fd);
                    chmod(full, 0644);
                    nfiles++;
                }
            }
        }
        off += 512 + ((sz + 511) & ~(size_t)511);
    }
    free(raw);
    int mfd = open(marker, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (mfd >= 0) close(mfd);
    char b[128]; snprintf(b, sizeof(b), "modfix unpacked %zu files OK", nfiles); logmsg(b);
}

static PyStatusWrap hook_InitFromConfig(const void *config) {
    setenv("PYTHONHOME", "/data/user/0/org.freecad.android/files/python-prefix", 1);
    setenv("PYTHONPATH", "/data/user/0/org.freecad.android/files/python-prefix/lib/python3.11", 1);
    setenv("PYTHONNOUSERSITE", "1", 1);
    int *p = (int *)config;
    p[0] = 2; p[1] = 0; p[2] = 1; p[3] = -1;
    PyStatusWrap r = orig_InitFromConfig(config);
    if (r.type == 0) fix_app_dirs_paths();
    return r;
}

static void prep_pivy_env(void) {
    static __thread int busy = 0;
    fix_app_dirs_paths();
    if (busy || !s_SimpleString) return;
    busy = 1;
    s_SimpleString("import FreeCAD as App\nApp.ConfigSet('AppHomePath', '/data/user/0/org.freecad.android/files')\n", NULL);
    busy = 0;
}

static char *replace_once_str(const char *src, const char *needle, const char *repl) {
    const char *p = strstr(src, needle);
    if (!p) return NULL;
    size_t pre = (size_t)(p - src), nl = strlen(needle), rl = strlen(repl), tail = strlen(p + nl);
    char *out = (char*)malloc(pre + rl + tail + 1);
    if (!out) return NULL;
    memcpy(out, src, pre); memcpy(out + pre, repl, rl); memcpy(out + pre + rl, p + nl, tail + 1);
    return out;
}

static const char *GUI_INIT_REPL =
    "try:\n"
    "    _wbs = Gui.listWorkbenches()\n"
    "    for _n, _wb in _wbs.items():\n"
    "        try:\n"
    "            _ic = getattr(_wb, 'Icon', '')\n"
    "            if not isinstance(_ic, str):\n"
    "                try: _wb.__dict__['Icon'] = ''\n"
    "                except Exception: pass\n"
    "                try: setattr(_wb, 'Icon', '')\n"
    "                except Exception: pass\n"
    "        except Exception:\n"
    "            pass\n"
    "except Exception:\n"
    "    pass\n"
    "try:\n"
    "    Gui.activateWorkbench(\"NoneWorkbench\")\n"
    "except Exception:\n"
    "    pass\n"
    "try:\n"
    "    Gui.activateWorkbench('PartWorkbench')\n"
    "except Exception:\n"
    "    pass\n";

static void* my_PyRun_StringFlags(const char *str, int start, void *g, void *l, void *flags) {
    char *patched = NULL;
    if (str) {
        if (strstr(str, "check_bundled_pivy")) prep_pivy_env();
        if (strstr(str, "del NoneWorkbench") && strstr(str, "activateWorkbench")) {
            patched = replace_once_str(str, "Gui.activateWorkbench(\"NoneWorkbench\")", GUI_INIT_REPL);
        }
    }
    void *r = orig_PyRun_StringFlags(patched ? patched : str, start, g, l, flags);
    if (patched) free(patched);
    return r;
}

static int my_eglChooseConfig(void *dpy, const int *attr, void **configs, int size, int *num) {
    int r = real_eglChooseConfig(dpy, attr, configs, size, num);
    int n = num ? *num : 0;
    if (r && n > 0) return r;
    int matches = 0; void *first_pick = NULL;
    if (real_eglGetConfigs && real_eglGetConfigAttrib) {
        void *allc[512]; int total = 0;
        if (real_eglGetConfigs(dpy, allc, 512, &total)) {
            for (int k = 0; k < total; k++) {
                int styp = 0;
                real_eglGetConfigAttrib(dpy, allc[k], 0x3033, &styp);
                if (styp & 4) { if (!first_pick) first_pick = allc[k]; matches++; }
            }
        }
    }
    if (!first_pick) return r;
    int to_fill = (size < matches) ? size : matches;
    for (int i = 0; i < to_fill; i++) configs[i] = first_pick;
    if (num) *num = matches;
    return 1;
}

struct PatchReq { const char *pat; const char *sym; void *newfn; void *orig; int count; };
static int patch_cb(struct dl_phdr_info *info, size_t sz, void *data) {
    (void)sz;
    struct PatchReq *req = (struct PatchReq *)data;
    if (!info->dlpi_name || (req->pat[0] && !strstr(info->dlpi_name, req->pat))) return 0;
    uintptr_t base = info->dlpi_addr;
    uintptr_t dyn = 0;
    for (int i = 0; i < info->dlpi_phnum; i++) {
        if (info->dlpi_phdr[i].p_type == PT_DYNAMIC) { dyn = base + info->dlpi_phdr[i].p_vaddr; break; }
    }
    if (!dyn) return 0;
    Elf64_Dyn *d = (Elf64_Dyn *)dyn;
    uintptr_t jmprel = 0, symtab = 0, strtab = 0; size_t pltsz = 0;
    for (int i = 0; d[i].d_tag != DT_NULL; i++) {
        if (d[i].d_tag == DT_JMPREL) jmprel = base + d[i].d_un.d_ptr;
        else if (d[i].d_tag == DT_PLTRELSZ) pltsz = d[i].d_un.d_val;
        else if (d[i].d_tag == DT_SYMTAB) symtab = base + d[i].d_un.d_ptr;
        else if (d[i].d_tag == DT_STRTAB) strtab = base + d[i].d_un.d_ptr;
    }
    if (!jmprel || !pltsz || !symtab || !strtab) return 0;
    Elf64_Rela *rela = (Elf64_Rela *)jmprel;
    long ps = sysconf(_SC_PAGESIZE);
    for (size_t k = 0; k < pltsz / sizeof(Elf64_Rela); k++) {
        if (ELF64_R_TYPE(rela[k].r_info) != R_AARCH64_JUMP_SLOT) continue;
        size_t idx = ELF64_R_SYM(rela[k].r_info);
        const char *name = (const char *)(strtab + ((Elf64_Sym *)symtab)[idx].st_name);
        if (strcmp(name, req->sym) != 0) continue;
        uintptr_t *slot = (uintptr_t *)(base + rela[k].r_offset);
        if (*slot == (uintptr_t)req->newfn) continue;
        if (!req->orig && *slot != 0) req->orig = (void *)(*slot);
        uintptr_t page = (uintptr_t)slot & ~((uintptr_t)ps - 1);
        if (mprotect((void *)page, (size_t)ps, PROT_READ | PROT_WRITE) == 0) {
            *slot = (uintptr_t)req->newfn;
            req->count++;
        }
    }
    return 0;
}
static void hook_pat(const char *pat, const char *sym, void *fn, void **orig_out) {
    struct PatchReq r = {pat, sym, fn, NULL, 0};
    dl_iterate_phdr(patch_cb, &r);
    if (orig_out && !*orig_out) *orig_out = r.orig;
}


static int (*orig_coin_eglBindAPI)(unsigned int) = NULL;
static void* (*orig_coin_eglGetProcAddress)(const char*) = NULL;
static void* (*gl4es_GetProcAddress_ptr)(const char*) = NULL;

static int my_coin_eglBindAPI(unsigned int api) {
    if (api == 0x30a2) { // EGL_OPENGL_API (desktop) not supported on Android EGL -> use ES API
        api = 0x30a0;    // EGL_OPENGL_ES_API
    }
    return orig_coin_eglBindAPI ? orig_coin_eglBindAPI(api) : 0;
}
static void* get_gl4es_handle(void) {
    static void *h = NULL;
    if (!h) { h = dlopen("libGL.so.1", RTLD_NOW); if (!h) h = dlopen("libGL.so", RTLD_NOW); }
    return h;
}
static void* my_coin_eglGetProcAddress(const char *name) {
    void *h = get_gl4es_handle();
    if (h && name) {
        void *p = dlsym(h, name);
        if (p) return p;
    }
    return orig_coin_eglGetProcAddress ? orig_coin_eglGetProcAddress(name) : NULL;
}
static void install_coin_hooks(void) {
    hook_pat("libCoin.so", "eglBindAPI", my_coin_eglBindAPI, (void**)&orig_coin_eglBindAPI);
    hook_pat("libCoin.so", "eglGetProcAddress", my_coin_eglGetProcAddress, (void**)&orig_coin_eglGetProcAddress);
}


extern void *orig_provide_0, *orig_provide_1, *orig_provide_2, *orig_provide_3;
extern void *orig_provide_4, *orig_provide_5, *orig_provide_6, *orig_provide_7;
extern void my_provide_0(void), my_provide_1(void), my_provide_2(void), my_provide_3(void);
extern void my_provide_4(void), my_provide_5(void), my_provide_6(void), my_provide_7(void);

static void install_provide_hooks(void) {
    hook_pat("", "_ZNK4Base15ServiceProvider7provideIN3App23CustomAttributeProviderEEEPT_v", (void*)my_provide_0, &orig_provide_0);
    hook_pat("", "_ZNK4Base15ServiceProvider7provideIN3App19PseudoShapeProviderEEEPT_v", (void*)my_provide_1, &orig_provide_1);
    hook_pat("", "_ZNK4Base15ServiceProvider7provideIN3App20CenterOfMassProviderEEEPT_v", (void*)my_provide_2, &orig_provide_2);
    hook_pat("", "_ZNK4Base15ServiceProvider7provideIN3App26SubObjectPlacementProviderEEEPT_v", (void*)my_provide_3, &orig_provide_3);
    hook_pat("", "_ZNK4Base15ServiceProvider7provideIN3Gui15StyleParameters16ParameterManagerEEEPT_v", (void*)my_provide_4, &orig_provide_4);
    hook_pat("", "_ZNK4Base15ServiceProvider7provideIN4Part22PreviewUpdateSchedulerEEEPT_v", (void*)my_provide_5, &orig_provide_5);
    hook_pat("", "_ZNK4Base15ServiceProvider7provideINS_11Translation10TranslatorEEEPT_v", (void*)my_provide_6, &orig_provide_6);
    hook_pat("", "_ZNK4Base15ServiceProvider7provideINS_16ConsoleSingleton6BridgeEEEPT_v", (void*)my_provide_7, &orig_provide_7);
}

static void do_hooks(void) {
    install_provide_hooks();
    install_coin_hooks();
    hook_pat("libFreeCADBase.so", "Py_InitializeFromConfig", hook_InitFromConfig, (void**)&orig_InitFromConfig);
    hook_pat("", "PyRun_StringFlags", my_PyRun_StringFlags, (void**)&orig_PyRun_StringFlags);
    hook_pat("", "eglChooseConfig", my_eglChooseConfig, NULL);
}

static void *watchdog(void *arg) {
    (void)arg;
    for (int i = 0; i < 60; i++) { usleep(500 * 1000); do_hooks(); }
    return NULL;
}

__attribute__((constructor))
static void install_hooks(void) {
    unpack_modfix_if_needed();
    setenv("QT_WIDGETS_RHI", "0", 1);
    setenv("QT_LOGGING_RULES", "*.warning=false", 1);
    int sfd = open("/data/user/0/org.freecad.android/files/native-stdio.log", O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (sfd >= 0) { dup2(sfd, 1); dup2(sfd, 2); if (sfd > 2) close(sfd); setvbuf(stdout, NULL, _IONBF, 0); setvbuf(stderr, NULL, _IONBF, 0); }
    void *hl = dlopen("libEGL.so", RTLD_NOW);
    if (hl) {
        real_eglChooseConfig = (int(*)(void*,const int*,void**,int,int*))dlsym(hl, "eglChooseConfig");
        real_eglGetConfigs = (int(*)(void*,void**,int,int*))dlsym(hl, "eglGetConfigs");
        real_eglGetConfigAttrib = (int(*)(void*,void*,int,int*))dlsym(hl, "eglGetConfigAttrib");
    }
    void *hp = dlopen("libpython3.11.so.1.0", RTLD_NOW); if (!hp) hp = dlopen("libpython3.11.so", RTLD_NOW);
    if (hp) s_SimpleString = (int(*)(const char*, void*))dlsym(hp, "PyRun_SimpleStringFlags");
    do_hooks();
    void *mq = dlopen("libmodqrc.so", RTLD_NOW | RTLD_GLOBAL);
    logmsg(mq ? "clean wrapper installed + libmodqrc loaded" : "libmodqrc load failed");
    pthread_t t; pthread_create(&t, NULL, watchdog, NULL); pthread_detach(t);
}
