#!/usr/bin/env bash
# Reproducible build of FreeCAD 26.3 Android hotfix from upstream CI APK.
# Usage: BASE_APK=/path/to/upstream.apk COIN_PY=/path/to/pivy/coin.py ./scripts/build-hotfix.sh
set -euo pipefail
HERE="$(cd "$(dirname "$0")/.." && pwd)"
BASE_APK="${BASE_APK:?set BASE_APK}"
COIN_PY="${COIN_PY:?set COIN_PY to matching Pivy coin.py (module-level missing GL/HAVE macros patched with getattr fallback)}"
OUT_APK="${OUT_APK:-$HERE/out/FreeCAD-26.3-android-arm64-fixed.apk}"
WORK="${WORK:-/tmp/fc-hotfix-build}"
KS="${KS:-$HOME/.android/debug.keystore}"
KS_PASS="${KS_PASS:-android}"
KS_ALIAS="${KS_ALIAS:-AndroidDebugKey}"
ANDROID_HOME="${ANDROID_HOME:-$HOME/Library/Android/sdk}"
NDKBIN="${ANDROID_NDK_HOME:-$ANDROID_HOME/ndk/28.2.13676358}/toolchains/llvm/prebuilt/darwin-x86_64/bin"
BT="$ANDROID_HOME/build-tools/36.0.0"
PATCHELF="${PATCHELF:-patchelf}"
RCC="${RCC:-/opt/homebrew/share/qt/libexec/rcc}"

rm -rf "$WORK" && mkdir -p "$WORK/qrc-cpp" "$WORK/qrc-obj"
unzip -q -o "$BASE_APK" 'lib/arm64-v8a/*' -d "$WORK/base"
LIB="$WORK/base/lib/arm64-v8a"

$NDKBIN/clang --target=aarch64-linux-android31 -shared -fPIC -O2 "$HERE/src/entry_shim.c" -o "$WORK/libfcentry.so" -ldl
$PATCHELF --add-needed libfcentry.so "$LIB/libFreeCAD_arm64-v8a.so"
$PATCHELF --add-needed libGL.so.1 "$LIB/libGLU.so"

python3 "$HERE/scripts/fetch-mod-python.py" "$WORK/srcroot"

python3 - "$WORK" "$RCC" << 'PY'
import subprocess, sys
w, rcc = sys.argv[1], sys.argv[2]
qrcs = [("Arch","src/Mod/BIM/Resources/Arch.qrc"),("Draft","src/Mod/Draft/Resources/Draft.qrc"),
        ("Help","src/Mod/Help/Resources/Help.qrc"),("Import","src/Mod/Import/Resources/Import.qrc"),
        ("Material","src/Mod/Material/Gui/Resources/Material.qrc"),("OpenSCAD","src/Mod/OpenSCAD/Resources/OpenSCAD.qrc"),
        ("Tux","src/Mod/Tux/Resources/Tux.qrc")]
for name, q in qrcs:
    subprocess.run([rcc, "--format-version","3","--no-compress","-name",name,"-o",f"{w}/qrc-cpp/{name}.cpp",f"{w}/srcroot/{q}"], check=True)
PY
for f in "$WORK"/qrc-cpp/*.cpp; do
  b="$(basename "$f" .cpp)"
  $NDKBIN/clang++ --target=aarch64-linux-android31 -std=c++17 -fPIC -O1 -c "$f" -o "$WORK/qrc-obj/$b.o"
done
$NDKBIN/clang++ --target=aarch64-linux-android31 -shared -Wl,-soname,libmodqrc.so -o "$WORK/libmodqrc.so" "$WORK"/qrc-obj/*.o "$LIB/libQt6Core_arm64-v8a.so" -ldl

python3 - "$WORK" "$COIN_PY" << 'PY'
import os, sys, tarfile, urllib.request
w, coin = sys.argv[1], sys.argv[2]
entries = []
src = os.path.join(w, "srcroot/src/Mod")
for r, dirs, files in os.walk(src):
    dirs.sort()
    for fn in sorted(files):
        if fn.endswith(".pyc") or fn.endswith(".qrc"): continue
        full = os.path.join(r, fn)
        entries.append((full, "Mod/" + os.path.relpath(full, src)))
entries.append((coin, "Mod/pivy/coin.py"))
te = os.path.join(w, "typing_extensions.py")
urllib.request.urlretrieve("https://raw.githubusercontent.com/python/typing_extensions/main/src/typing_extensions.py", te)
entries.append((te, "python-prefix/lib/python3.11/site-packages/typing_extensions.py"))
for n in ['Arch_rc','Draft_rc','Help_rc','Import_rc','Material_rc','OpenSCAD_rc','Tux_rc']:
    p = os.path.join(w, n + ".py"); open(p, "w").write("# Qt resources registered by libmodqrc.so\n")
    entries.append((p, f"Mod/{n}.py"))
with tarfile.open(os.path.join(w, "modfix.tar.gz"), "w:gz", compresslevel=9) as tf:
    for full, arc in entries:
        i = tf.gettarinfo(full, arcname=arc); i.uid = 0; i.gid = 0; i.uname = ""; i.gname = ""
        with open(full, "rb") as f: tf.addfile(i, f)
PY

cat > "$WORK/mfblob.S" << 'ASM'
.section .rodata
.balign 16
.global _binary_mfblob_bin_start
_binary_mfblob_bin_start:
.incbin "modfix.tar.gz"
.global _binary_mfblob_bin_end
_binary_mfblob_bin_end:
.section .note.GNU-stack,"",@progbits
ASM
(cd "$WORK" && $NDKBIN/clang --target=aarch64-linux-android31 -c mfblob.S -o mfblob.o)
$NDKBIN/clang++ --target=aarch64-linux-android31 -fPIC -O2 -std=c++17 -c "$HERE/src/paths_fix.cpp" -o "$WORK/paths_fix.o"
$NDKBIN/clang --target=aarch64-linux-android31 -fPIC -O2 -c "$HERE/src/pywrap_clean.c" -o "$WORK/pywrap_clean.o"
$NDKBIN/clang++ --target=aarch64-linux-android31 -fPIC -O2 -std=c++17 -c "$HERE/src/service_fix.cpp" -o "$WORK/service_fix.o"
$NDKBIN/clang++ --target=aarch64-linux-android31 -shared -Wl,-z,noexecstack "$WORK/pywrap_clean.o" "$WORK/service_fix.o" "$WORK/paths_fix.o" "$WORK/mfblob.o" -o "$WORK/libpywrap.so" -llog -ldl -lz -lc++_shared
$PATCHELF --add-needed libpywrap.so "$LIB/libFreeCADBase.so"

python3 - "$BASE_APK" "$WORK" << 'PY'
import sys, zipfile, os
base, w = sys.argv[1], sys.argv[2]
rep = {f"lib/arm64-v8a/{n}": f"{w}/base/lib/arm64-v8a/{n}" for n in ["libFreeCADBase.so","libFreeCAD_arm64-v8a.so","libGLU.so"]}
add = {
  "lib/arm64-v8a/libpywrap.so": f"{w}/libpywrap.so",
  "lib/arm64-v8a/libmodqrc.so": f"{w}/libmodqrc.so",
  "lib/arm64-v8a/libfcentry.so": f"{w}/libfcentry.so",
  "lib/arm64-v8a/libGL.so.1": f"{w}/base/lib/arm64-v8a/libGL.so",
  "lib/arm64-v8a/libpython3.11.so.1.0": f"{w}/base/lib/arm64-v8a/libpython3.11.so",
}
with zipfile.ZipFile(base) as zin, zipfile.ZipFile(f"{w}/raw.apk", "w") as zout:
    for it in zin.infolist():
        if it.filename in add: continue
        if it.filename in rep:
            zi = zipfile.ZipInfo(it.filename, it.date_time); zi.compress_type = zipfile.ZIP_STORED
            with open(rep[it.filename], "rb") as f: zout.writestr(zi, f.read())
        else:
            zout.writestr(it, zin.read(it.filename))
    for arc, p in add.items():
        zi = zipfile.ZipInfo(arc, (2026,12,30,0,0,0)); zi.compress_type = zipfile.ZIP_STORED
        with open(p, "rb") as f: zout.writestr(zi, f.read())
PY
mkdir -p "$(dirname "$OUT_APK")"
"$BT/zipalign" -P 16 -f 4 "$WORK/raw.apk" "$WORK/aligned.apk"
"$BT/apksigner" sign --ks "$KS" --ks-pass "pass:$KS_PASS" --key-pass "pass:$KS_PASS" --ks-key-alias "$KS_ALIAS" --out "$OUT_APK" "$WORK/aligned.apk"
echo "Built: $OUT_APK"
