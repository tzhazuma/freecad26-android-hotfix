#include <any>
#include <deque>
#include <map>
#include <string>
#include <cstddef>
#include <android/log.h>

namespace {

struct ServiceDescriptorLayout {
    char pre[24];
    std::any val;
};
static_assert(sizeof(ServiceDescriptorLayout) == 56, "ServiceDescriptor size mismatch");
static_assert(offsetof(ServiceDescriptorLayout, val) == 24, "ServiceDescriptor any offset mismatch");

using ServiceMap = std::map<std::string, std::deque<ServiceDescriptorLayout>>;
using AnyHandleFn = void* (*)(int, const void*, void*, const void*, const void*);
using ProvideFn = void* (*)(void*);

void* provide_fallback(void* self, const char* key) {
    if (!self || !key) return nullptr;
    ServiceMap* m = reinterpret_cast<ServiceMap*>(self);
    auto it = m->find(std::string(key));
    if (it == m->end()) return nullptr;
    for (auto& sd : it->second) {
        if (!sd.val.has_value()) continue;
        void** slot = reinterpret_cast<void**>(&sd.val);
        AnyHandleFn fn = reinterpret_cast<AnyHandleFn>(*slot);
        if (!fn) continue;
        const void* ti = fn(4, &sd.val, nullptr, nullptr, nullptr);
        if (!ti) continue;
        void* holder = fn(3, &sd.val, nullptr, ti, nullptr);
        if (holder) {
            void* svc = *reinterpret_cast<void**>(holder);
            if (svc) return svc;
        }
    }
    return nullptr;
}

void* call_or_fallback(void* self, ProvideFn orig, const char* key) {
    if (orig) {
        try {
            void* r = orig(self);
            if (r) return r;
        } catch (...) {
        }
    }
    void* r = provide_fallback(self, key);
    if (r) {
        __android_log_print(ANDROID_LOG_INFO, "pywrap", "provide fallback recovered key=%s ptr=%p", key, r);
    }
    return r;
}

} // namespace

extern "C" {
void* orig_provide_0 = nullptr;
void* orig_provide_1 = nullptr;
void* orig_provide_2 = nullptr;
void* orig_provide_3 = nullptr;
void* orig_provide_4 = nullptr;
void* orig_provide_5 = nullptr;
void* orig_provide_6 = nullptr;
void* orig_provide_7 = nullptr;

void* my_provide_0(void* self) {
    return call_or_fallback(self, (ProvideFn)orig_provide_0, "N3App23CustomAttributeProviderE");
}
void* my_provide_1(void* self) {
    return call_or_fallback(self, (ProvideFn)orig_provide_1, "N3App19PseudoShapeProviderE");
}
void* my_provide_2(void* self) {
    return call_or_fallback(self, (ProvideFn)orig_provide_2, "N3App20CenterOfMassProviderE");
}
void* my_provide_3(void* self) {
    return call_or_fallback(self, (ProvideFn)orig_provide_3, "N3App26SubObjectPlacementProviderE");
}
void* my_provide_4(void* self) {
    return call_or_fallback(self, (ProvideFn)orig_provide_4, "N3Gui15StyleParameters16ParameterManagerE");
}
void* my_provide_5(void* self) {
    return call_or_fallback(self, (ProvideFn)orig_provide_5, "N4Part22PreviewUpdateSchedulerE");
}
void* my_provide_6(void* self) {
    return call_or_fallback(self, (ProvideFn)orig_provide_6, "N4Base11Translation10TranslatorE");
}
void* my_provide_7(void* self) {
    return call_or_fallback(self, (ProvideFn)orig_provide_7, "N4Base16ConsoleSingleton6BridgeE");
}
}
