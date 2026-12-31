# FreeCAD 26.3 Android arm64 启动闪退热修版

基于上游 FreeCAD `26.3` CI Android 构建（`org.freecad.android`，`versionName=26.3`, `versionCode=26300`）的启动修复版。在 vivo 平板（Android 17 / arm64 / Mali GPU）真机实测可完整启动进入 FreeCAD 主界面（工具栏、21 个注册工作台、Welcome/Start 页正常显示，首次启动自包含解包缺失的 Mod Python 模块）。修复版 APK 在 Releases 提供。

## 上游 `26.3` Android 包的根因链与对应修复

1. **库文件名与 SONAME 不一致**：APK 内 gl4es 文件名为 `libGL.so` 但 SONAME 是 `libGL.so.1`，Python 库 SONAME 是 `libpython3.11.so.1.0`（zip 内只有 `libpython3.11.so`）；且 `libGLU.so` 缺 `DT_NEEDED` GL 库。修复：加入 `ZIP_STORED` 别名条目 `libGL.so.1`、`libpython3.11.so.1.0`，并用 `patchelf` 补 `libGLU.so` 的 `DT_NEEDED libGL.so.1`。
2. **Qt 入口 `dlsym("main")` 为 NULL**：入口导出符号是 `freecad_gui_main` 而非 `main`。修复：`src/entry_shim.c` 编译为 `libfcentry.so` 导出 `main` 转发并设为 `libFreeCAD_arm64-v8a.so` 的 `DT_NEEDED`。
3. **Python `Py_InitializeFromConfig` 失败（`Failed to init from config`）**：FreeCAD 用 IsolatedConfig 且不设 `config.home`，且 bionic 按 BFS 把符号直接绑到 `libpython`。修复：`libpywrap.so` 构造器改写 `libFreeCADBase.so` GOT 中 `Py_InitializeFromConfig` 槽位，设置 `PYTHONHOME`/`PYTHONPATH` 并写 config 头字段 `(2,0,1,-1)` 后调原函数。
4. **EGL `eglChooseConfig` 返回 0 配置 → `eglCreateWindowSurface` 报 `0x3005` → `qFatal`**：修复：`libpywrap` 钩 `eglChooseConfig`，原请求无匹配时从 `eglGetConfigs` 选带 `EGL_WINDOW_BIT` 的真实窗口配置。
5. **`App.getHomePath()` 错误为 `/system` 及 `wb.Icon` 为 `None`**：
   - `libpywrap` 调 `src/paths_fix.cpp` 直接修正 `_appDirs` 的 `homePath`(+0x8) 与 `resourceDir`(+0xb0) `std::string` 成员指向 `/data/user/0/org.freecad.android/files` 与其 `share` 子目录（同时 `App.ConfigSet('AppHomePath', ...)`）。
   - 内置工作台 `Icon` 为 `None` 导致 `Gui::Application::workbenchIcon` 的 `Py::String` 校验抛 `Py::TypeError`；`libpywrap` 在 `FreeCADGuiInit.py` 执行前规范化工作台 `Icon` 为字符串并安全激活工作台。
6. **上游包缺失 Mod Python 与 Qt 资源文件**：
   - 上游 APK 内 `Init.py`/`InitGui.py` 数量为 0，Pivy 缺 SWIG 生成的 `coin.py`，也缺 `typing_extensions.py`。修复：把上游 tag `26.3` 全部 `src/Mod` `.py`/`.ui`、Pivy 0.6.12 编译产物的 `coin.py`（缺失的桌面 GL/HAVE 宏常量已加安全回退）及 `typing_extensions.py` 内嵌到 `libpywrap.so`（gzip tar 经 `.incbin` 链接进 `.rodata`），首次启动自动解包到应用 `files/`（标记 `.modfix26-v3`）。
   - `:/ui/...` Qt 资源缺失导致 `UI file does not exist`：用 Qt6 `rcc` 将 Arch/Draft/Help/Import/Material/OpenSCAD/Tux 共 7 个 `.qrc` 编成 C++ 并链接成 `libmodqrc.so`（自带 `qInitResources` 静态构造器），放进 APK 原生库目录由 `libpywrap` 启动时 `dlopen` 注册。

## 安装

- APK 见 GitHub Releases（`FreeCAD-26.3-android-arm64-fixed.apk`）。本包使用统一调试签名（证书 SHA-256：`9c0dbe75bdd9397ed171b8562105d9d51e814753ef9b488634cf0fb60524f066`），同签名可直接 `adb install -r` 覆盖保数据。
- 首次冷启动会自动解压约 2870 个 Mod Python 文件（几秒），之后秒开。Android 17 若弹 16KB 提示点“不再显示”即可。
- 后续 v27–v29 修复：为 `libCoin.so` 增加 `eglBindAPI` 映射（桌面 `EGL_OPENGL_API` 映射到 `EGL_OPENGL_ES_API`）与 `eglGetProcAddress` 重定向到 gl4es `dlsym` 函数表，解决打开样例 3D 文档时 Coin `cc_glglue` 函数指针为空导致的 SIGSEGV；内嵌补充 `CAM/Fem/BIM` 缺失的工作台图标（标记 `.modfix26-v3`）。
- 后续 v31 修复（`src/service_fix.cpp`）：Python 层 `bad any cast`（Draft `hasattr`/`getattr` 大量报错）的根因是 `Base::ServiceProvider::provide<T>()` 内部 `std::any` 的跨 DSO RTTI 比较（NDK libc++ `_LIBCPP_TYPEINFO_COMPARISON_IMPLEMENTATION=1` 只比 `type_info` 内字符串指针地址，跨 `.so` 不一致）失败抛 `std::bad_any_cast`。`libpywrap` 对全部 8 个 `ServiceProvider::provide` 模板实例做纯 GOT 数据槽钩子（先调原函数，若抛异常或返回空则回退遍历 `ServiceProvider` 内部的 `std::map<std::string, std::deque<ServiceDescriptor>>`，用 `std::any` 自身 handler 的 `_TypeInfo` 与 `_Get` 回调并传入 any 自身的 `type_info` 指针安全取出真实服务指针）。真机实测：Python 日志中 `bad any cast` 计数为 0，打开 `EngineBlock.FCStd` 样例不再闪退，经 `touch` + `doc.recompute()` 后 36/36 个对象状态均为 `Up-to-date`、实体形状正常恢复。
- 当前上游 `26.3` CI 包残留的底层问题（已在日志中定位到源码与栈，未用热修做高风险内存改写）：
  - `afterRestore` 仍会打印 16 行 `Failed to restore ...: unknown exception`：这些对象在 `onDocumentRestored` 的附件扩展 `AttachExtension::isAttacherActive()` 中抛出 `Attacher::ExceptionCancel`（上游继承自 `Base::Exception`，`isAttacherActive` 本有 `catch (Base::Exception&)`），但官方 CI 包在 `libFreeCADBase.so` 内嵌了静态 `libc++abi`/`__cxa_throw`（与 `libc++_shared.so` 并存，`__cxa_init_primary_exception` 返回偏移后的头指针再经私有 unwinder 入口处理），异常人格函数/运行时混用导致该 typed catch 未被选中，被 `Document.cpp:2324` 的 `catch(...)` 记录；不影响后续 Python 层重算。
  - 官方包的 3D 视口仍显示 Qt 背景灰色：Qt 平台插件 `libplugins_platforms_qtforandroid` 的 `QAndroidPlatformOpenGLContext` 报 `makeCurrent(): no EGLSurface` 与 `QRhiGles2: Failed to make context current` / `Failed to create QRhi for QBackingStoreRhiSupport`（EGL context 和窗口 surface 创建本身返回成功，是 Qt 窗口 Java Surface/ANativeWindow 生命周期状态问题），因此 Coin 视口未能合成进 Qt 画面。
  - 可选 `WizardShaft` 因未内置 `numpy` 跳过（仅工作台向导脚本提示，不影响主程序）。

## 复现构建

见 `scripts/build-hotfix.sh`（依赖 NDK r28、`patchelf`、build-tools 36 `zipalign`/`apksigner`、Qt6 `rcc`、本机 debug.keystore 或环境变量指定）。第三方代码遵循各自开源许可。
