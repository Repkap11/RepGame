#Android app
JAVA_HOME_LOC = ~/.jdks/jbr-21.0.13.1

# Legacy asset paths from before shaders/bitmaps/fonts were embedded as
# .incbin blobs in libRepGameAndroid.so — clean-android still wipes them so
# existing checkouts don't ship stale files.
ANDROID_LEGACY_DIRS = android/app/src/main/assets/shaders android/app/src/main/assets/fonts
ANDROID_LEGACY_FILES = android/app/src/main/res/raw/blocks.bin android/app/src/main/res/raw/mobs.bin android/app/src/main/res/raw/sky4.bin

# Offline 2009scape bridge flavor: cargo builds the rt4-export-scene binary
# for aarch64-linux-android with the NDK clang linker (same env as
# 2009scape-client-rs's tools/android.sh), and the cache is staged as
# STORED assets — out/android-bridge/{assets,jniLibs} feed the bridge
# flavor's sourceSets in android/app/build.gradle. RT4_DIR comes from common.mk.
ANDROID_SDK ?= $(shell sed -n 's/^sdk.dir=//p' android/local.properties)
ANDROID_NDK ?= $(ANDROID_SDK)/ndk/27.3.13750724
RT4_ANDROID_TOOLCHAIN = $(ANDROID_NDK)/toolchains/llvm/prebuilt/linux-x86_64
RT4_ANDROID_CLANG = $(RT4_ANDROID_TOOLCHAIN)/bin/aarch64-linux-android26-clang
RT4_ANDROID_ENV = CARGO_TARGET_AARCH64_LINUX_ANDROID_LINKER=$(RT4_ANDROID_CLANG) \
	CARGO_TARGET_AARCH64_LINUX_ANDROID_RUSTFLAGS="-C link-arg=-Wl,-z,max-page-size=16384" \
	CC_aarch64_linux_android=$(RT4_ANDROID_CLANG) \
	AR_aarch64_linux_android=$(RT4_ANDROID_TOOLCHAIN)/bin/llvm-ar
ANDROID_BRIDGE_STAGE = out/android-bridge

all: android

android-find-new-files:
	touch ./android/app/CMakeLists.txt

# Release is the everyday build: optimized native code (CMake Release =>
# -O3 -DNDEBUG) signed with the debug key so it installs without a keystore.
android: android-find-new-files
	JAVA_HOME=${JAVA_HOME_LOC} ./android/gradlew --console=plain -q -p android assembleNormalRelease

# Debug build keeps normal debug flags (no -O) so the native code is
# debuggable — use this when you need gdb/lldb on device.
android_debug: android-find-new-files
	JAVA_HOME=${JAVA_HOME_LOC} ./android/gradlew --console=plain -q -p android assembleNormalDebug

android-run: android
	adb shell input keyevent KEYCODE_WAKEUP
	JAVA_HOME=${JAVA_HOME_LOC} ./android/gradlew --console=plain -q -p android installNormalRelease
	adb logcat -c
	adb shell monkey -p com.repkap11.${TARGET_LOWER} -c android.intent.category.LAUNCHER 1
	adb logcat -s ${TARGET}Android -v brief

android_debug-run: android_debug
	adb shell input keyevent KEYCODE_WAKEUP
	JAVA_HOME=${JAVA_HOME_LOC} ./android/gradlew --console=plain -q -p android installNormalDebug
	adb logcat -c
	adb shell monkey -p com.repkap11.${TARGET_LOWER} -c android.intent.category.LAUNCHER 1
	adb logcat -s ${TARGET}Android -v brief

android-bridge: android-find-new-files android-bridge-stage
	JAVA_HOME=${JAVA_HOME_LOC} ./android/gradlew --console=plain -q -p android assembleBridgeRelease

android-bridge_debug: android-find-new-files android-bridge-stage
	JAVA_HOME=${JAVA_HOME_LOC} ./android/gradlew --console=plain -q -p android assembleBridgeDebug

android-bridge-run: android-bridge
	adb shell input keyevent KEYCODE_WAKEUP
	JAVA_HOME=${JAVA_HOME_LOC} ./android/gradlew --console=plain -q -p android installBridgeRelease
	adb logcat -c
	adb shell monkey -p com.repkap11.${TARGET_LOWER}.scape -c android.intent.category.LAUNCHER 1
	adb logcat -s ${TARGET}Android rt4scene -v brief

android-bridge_debug-run: android-bridge_debug
	adb shell input keyevent KEYCODE_WAKEUP
	JAVA_HOME=${JAVA_HOME_LOC} ./android/gradlew --console=plain -q -p android installBridgeDebug
	adb logcat -c
	adb shell monkey -p com.repkap11.${TARGET_LOWER}.scape -c android.intent.category.LAUNCHER 1
	adb logcat -s ${TARGET}Android rt4scene -v brief

# Rust scene server binary for aarch64 + the cache as staged APK assets. The
# lib*.so name is what makes the APK extract it into nativeLibraryDir — the
# app execs it there as a child process (useLegacyPackaging on the bridge
# flavor). Re-run `rustup target add aarch64-linux-android` if missing.
android-bridge-stage:
	$(RT4_ANDROID_ENV) cargo build --release --manifest-path $(RT4_DIR)/Cargo.toml -p rt4-app --bin rt4-export-scene --target aarch64-linux-android
	rm -rf $(ANDROID_BRIDGE_STAGE)
	mkdir -p $(ANDROID_BRIDGE_STAGE)/assets/cache $(ANDROID_BRIDGE_STAGE)/jniLibs/arm64-v8a
	cp -aL $(RT4_DIR)/cache/main_file_cache.* $(ANDROID_BRIDGE_STAGE)/assets/cache/
	cp -aL $(RT4_DIR)/cache/xteas.json $(ANDROID_BRIDGE_STAGE)/assets/cache/
	cp -aL $(RT4_DIR)/target/aarch64-linux-android/release/rt4-export-scene $(ANDROID_BRIDGE_STAGE)/jniLibs/arm64-v8a/librt4_export_scene.so

deploy: android-deploy

android-deploy: android
	rsync android/app/build/outputs/apk/normal/release/${TARGET}-normal-release.apk paul@repkap11.com:/home/paul/website/${TARGET_LOWER}/${TARGET}.apk

clean: clean-android

clean-android:
	rm -f $(ANDROID_LEGACY_FILES)
	rm -rf $(ANDROID_LEGACY_DIRS)
	rm -rf android/app/.externalNativeBuild
	rm -rf $(ANDROID_BRIDGE_STAGE)
	JAVA_HOME=${JAVA_HOME_LOC} ./android/gradlew --console=plain -q -p android clean

.PHONY: android android_debug android-run android_debug-run clean-android android-deploy android-find-new-files android-bridge android-bridge_debug android-bridge-run android-bridge_debug-run android-bridge-stage
