#!/bin/bash
# Builds the standalone Vulkan probe APK WITHOUT Gradle: javac -> d8 -> aapt2 link (manifest only) -> zip in classes.dex + lib/arm64-v8a/libsamplingprobe.so -> zipalign -> apksigner (debug key).
# usage (repository root): ANDROID_HOME=... BT=34.0.0 PLAT=android-34 tests/android-vkprobe-apk/build-apk.sh PROBE_BINARY OUTDIR
#   PROBE_BINARY = the arm64-v8a sampling_probe built by tests/android-probe/ci-build-android.sh. Exit 0 = APK built; verification is a separate script (verify-apk.sh).
set -eu -o pipefail
PROBE=${1:?usage: build-apk.sh PROBE_BINARY OUTDIR}; OUT=${2:?usage: build-apk.sh PROBE_BINARY OUTDIR}
mkdir -p "$OUT"; OUT=$(cd "$OUT" && pwd); PROBE=$(cd "$(dirname "$PROBE")" && pwd)/$(basename "$PROBE")
SDK=${ANDROID_HOME:-${ANDROID_SDK_ROOT:?set ANDROID_HOME}}; BT=${BT:-34.0.0}; PLAT=${PLAT:-android-34}
B=$SDK/build-tools/$BT; JAR=$SDK/platforms/$PLAT/android.jar
D=$(cd "$(dirname "$0")" && pwd)
for f in "$B/aapt2" "$B/d8" "$B/zipalign" "$B/apksigner" "$JAR" "$PROBE"; do [ -e "$f" ] || { echo "FAIL: missing $f" >&2; exit 1; }; done
rm -rf "$OUT/work"; mkdir -p "$OUT/work/classes" "$OUT/work/dex" "$OUT/work/lib/arm64-v8a"
W=$OUT/work
javac -Xlint:all --release 8 -cp "$JAR" -d "$W/classes" "$D"/src/dev/muns/vkprobe/*.java 2> "$OUT/javac.log" || { cat "$OUT/javac.log" >&2; echo "FAIL: javac" >&2; exit 1; }
cat "$OUT/javac.log"
"$B/d8" --lib "$JAR" --release --min-api 30 --output "$W/dex" $(find "$W/classes" -name '*.class')
"$B/aapt2" link -o "$W/base.apk" -I "$JAR" --manifest "$D/AndroidManifest.xml" --min-sdk-version 30 --target-sdk-version 34 --version-code 1 --version-name 1.0
cp "$PROBE" "$W/lib/arm64-v8a/libsamplingprobe.so"
( cd "$W/dex" && zip -q -X "$W/base.apk" classes.dex )
( cd "$W" && zip -q -X -r "$W/base.apk" lib )
"$B/zipalign" -p -f 4 "$W/base.apk" "$W/aligned.apk"
if [ ! -f "$OUT/debug.keystore" ]; then keytool -genkeypair -keystore "$OUT/debug.keystore" -storepass android -keypass android -alias vkprobe -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=vkprobe debug,O=none" >/dev/null 2>&1; fi
"$B/apksigner" sign --ks "$OUT/debug.keystore" --ks-pass pass:android --key-pass pass:android --ks-key-alias vkprobe --out "$OUT/vkprobe.apk" "$W/aligned.apk"
ls -l "$OUT/vkprobe.apk"
