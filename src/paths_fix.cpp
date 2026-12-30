#include <string>
#include <dlfcn.h>

extern "C" int fix_app_dirs_paths(void) {
    void *h = dlopen("libFreeCADApp.so", RTLD_NOW | RTLD_NOLOAD);
    if (!h) return -1;
    void *sym = dlsym(h, "_ZN3App11Application8_appDirsE");
    if (!sym) return -2;
    void *obj = *(void **)sym;
    if (!obj) return -3;
    const char *base = "/data/user/0/org.freecad.android/files";
    std::string *home = reinterpret_cast<std::string *>((char *)obj + 0x8);
    std::string *res = reinterpret_cast<std::string *>((char *)obj + 0xb0);
    *home = std::string(base);
    *res = std::string(base) + "/share";
    return 0;
}
