#Used to install platform build tools on linux host

# Host-built AppImage (not portable — uses your host's glibc and libs)
appimage-host: $(APPIMAGE_OUT)/$(TARGET)-1-x86_64.AppImage

appimage-host-run: appimage-host
	$(APPIMAGE_OUT)/$(TARGET)-1-x86_64.AppImage

# Portable AppImage built inside Docker (Ubuntu 24.04, glibc 2.38 floor)
# Uses separate output dirs (out/linux-portable, out/appimage-portable) so
# host and Docker artifacts don't clobber each other.
appimage-portable: | docker-image
	docker run --network=$(DOCKER_NETWORK) \
		--user $(shell id -u):$(shell id -g) \
		--rm --init \
		-v $(shell pwd):/home/$(shell whoami)/RepGame \
		--privileged \
	repgame make appimage-host LINUX_OUT=out/linux-portable APPIMAGE_OUT=out/appimage-portable

appimage-portable-run: appimage-portable
	out/appimage-portable/$(TARGET)-1-x86_64.AppImage

appimage-portable-deploy: appimage-portable
	rsync out/appimage-portable/$(TARGET)-1-x86_64.AppImage paul@repkap11.com:/home/paul/website/${TARGET_LOWER}

all: appimage-host
deploy: appimage-portable-deploy

clean: clean-appimage

clean-appimage:
	rm -rf out/appimage out/appimage-portable

install: appimage_build
appimage_build:
	mkdir -p appimage_build/
	wget https://github.com/linuxdeploy/linuxdeploy/releases/download/continuous/linuxdeploy-x86_64.AppImage -O appimage_build/linuxdeploy-x86_64.AppImage
	chmod +x appimage_build/linuxdeploy-x86_64.AppImage

$(APPIMAGE_OUT)/image/.stamp: $(LINUX_OUT)/release/$(TARGET) src/linux/com.repkap11.repgame.desktop src/linux/$(TARGET)AppRun bitmaps/icons/icon_512.png appimage_build | out
	rm -rf $(APPIMAGE_OUT)/image
	mkdir -p $(APPIMAGE_OUT)/image
# linuxdeploy installs the icon by filename; it must match the Icon= key in
# the desktop file (com.repkap11.repgame), so stage it under the app-id name.
	cp bitmaps/icons/icon_512.png $(APPIMAGE_OUT)/com.repkap11.repgame.png
# Exclude Wayland/libdecor libs from bundling so the AppImage uses the host's
# Wayland stack at runtime. Bundled Wayland libs from the Docker build (Ubuntu
# 24.04) can be incompatible with the host's Wayland compositor (e.g. Ubuntu 26.04).
	appimage_build/linuxdeploy-x86_64.AppImage \
		--verbosity=2 \
		--appdir $(APPIMAGE_OUT)/image \
		--executable $(LINUX_OUT)/release/$(TARGET) \
		--desktop-file src/linux/com.repkap11.repgame.desktop \
		--icon-file $(APPIMAGE_OUT)/com.repkap11.repgame.png \
		--exclude-library='libwayland-client.so*' \
		--exclude-library='libwayland-cursor.so*' \
		--exclude-library='libwayland-egl.so*' \
		--exclude-library='libdrm_amdgpu.so*' \
		--exclude-library='libdecor-0.so*'
# libamdhip64 is dlopened by hip_shim.cpp, not linked, so linuxdeploy can't
# see any of the ROCm runtime — copy the whole set into usr/lib so HIP
# works with no ROCm install (the exe's $ORIGIN/../lib RUNPATH resolves
# them). The list mirrors docker.mk's gpu-prebuilt harvest plus the
# dlopened libamd_comgr (mandatory — its absence drops the GPU agent) and
# libhsakmt (needed only by ROCm<=6 libhsa-runtime64 — skipped silently
# when absent). libdrm/libdrm_amdgpu/libz stay unbundled: they must match
# the host — a bundled ROCm libdrm_amdgpu makes host Mesa drop to llvmpipe.
# Gated on the HIP objects existing so a non-HIP build bundles nothing.
	@if ls $(LINUX_OUT)/cmake-release/gpu/linux/hip/*.o >/dev/null 2>&1; then \
		for soname in libamdhip64 libhsa-runtime64 librocprofiler-register libamd_comgr \
				libelf libnuma libzstd libbsd libmd libffi libhsakmt; do \
			lib=$$(ldconfig -p | grep 'x86-64' | grep -m1 "$$soname\.so\.[0-9]" | awk '{print $$NF}'); \
			if [ -n "$$lib" ]; then \
				cp -aL "$$lib" $(APPIMAGE_OUT)/image/usr/lib/; \
			elif [ $$soname != libhsakmt ]; then \
				echo "appimage: WARNING $$soname not found — HIP will not work"; \
			fi; \
		done; \
	fi
# Replace linuxdeploy's default AppRun (which ignores the desktop file's
# Exec= args) with a custom one that defaults to World1 + repkap11.com when
# the AppImage is launched with no arguments. Explicit CLI args still win.
	rm -f $(APPIMAGE_OUT)/image/AppRun
	cp src/linux/$(TARGET)AppRun $(APPIMAGE_OUT)/image/AppRun
	chmod +x $(APPIMAGE_OUT)/image/AppRun
	touch $@

$(APPIMAGE_OUT)/$(TARGET)-1-x86_64.AppImage: appimage_build $(APPIMAGE_OUT)/image/.stamp
	VERSION=1 appimage_build/linuxdeploy-x86_64.AppImage \
		--verbosity=2 \
		--desktop-file src/linux/com.repkap11.repgame.desktop \
		--icon-file $(APPIMAGE_OUT)/com.repkap11.repgame.png \
		--appdir $(APPIMAGE_OUT)/image --output appimage \
		--exclude-library='libwayland-client.so*' \
		--exclude-library='libwayland-cursor.so*' \
		--exclude-library='libwayland-egl.so*' \
		--exclude-library='libdrm_amdgpu.so*' \
		--exclude-library='libdecor-0.so*'
	mv $(TARGET)-1-x86_64.AppImage $(APPIMAGE_OUT)/

# Separate 2009scape bridge AppImage. This intentionally does not change the
# ordinary RepGame AppImage above: the bridge artifact additionally bundles
# the unified Rust rt4-bridge daemon and the 2009scape cache.
RT4_BRIDGE_STAGE ?= out/rt4-bridge-bundle
BRIDGE_APPIMAGE_OUT ?= out/appimage-bridge
BRIDGE_APPIMAGE_NAME ?= RepGame2009scapeBridge-1-x86_64.AppImage

appimage-bridge-host:
	$(MAKE) appimage-bridge-stage
	$(MAKE) appimage-bridge-host-inner LINUX_OUT=out/linux BRIDGE_APPIMAGE_OUT=out/appimage-bridge

appimage-bridge-host-inner: $(BRIDGE_APPIMAGE_OUT)/$(BRIDGE_APPIMAGE_NAME)

appimage-bridge-host-run: appimage-bridge-host
	$(BRIDGE_APPIMAGE_OUT)/$(BRIDGE_APPIMAGE_NAME)

# Build the Rust daemon on the host (the Docker image intentionally has no
# Rust toolchain), stage the binary/cache inside this repository mount, then
# perform the portable RepGame/AppImage link in Docker.
appimage-bridge-portable: | docker-image
	$(MAKE) appimage-bridge-stage
	docker run --network=$(DOCKER_NETWORK) \
		--user $(shell id -u):$(shell id -g) \
		--rm --init \
		-v $(shell pwd):/home/$(shell whoami)/RepGame \
		--privileged \
	repgame make appimage-bridge-host-inner LINUX_OUT=out/linux-portable BRIDGE_APPIMAGE_OUT=out/appimage-bridge-portable

appimage-bridge-portable-run: appimage-bridge-portable
	out/appimage-bridge-portable/$(BRIDGE_APPIMAGE_NAME)

appimage-bridge-portable-deploy: appimage-bridge-portable
	rsync out/appimage-bridge-portable/$(BRIDGE_APPIMAGE_NAME) paul@repkap11.com:/home/paul/website/${TARGET_LOWER}

appimage-bridge-stage:
	cargo build --release --manifest-path $(RT4_DIR)/Cargo.toml -p rt4-app --bin rt4-bridge
	rm -rf $(RT4_BRIDGE_STAGE)
	mkdir -p $(RT4_BRIDGE_STAGE)
	cp -aL $(RT4_DIR)/target/release/rt4-bridge $(RT4_BRIDGE_STAGE)/rt4-bridge
	cp -aL $(RT4_DIR)/cache $(RT4_BRIDGE_STAGE)/cache

$(BRIDGE_APPIMAGE_OUT)/image/.stamp: $(LINUX_OUT)/release/$(TARGET) src/linux/com.repkap11.repgame.bridge.desktop src/linux/$(TARGET)BridgeAppRun bitmaps/icons/icon_512.png appimage_build $(RT4_BRIDGE_STAGE)/rt4-bridge | out
	rm -rf $(BRIDGE_APPIMAGE_OUT)/image
	mkdir -p $(BRIDGE_APPIMAGE_OUT)/image/usr/share/rt4
	cp -aL $(RT4_BRIDGE_STAGE)/cache $(BRIDGE_APPIMAGE_OUT)/image/usr/share/rt4/cache
	cp bitmaps/icons/icon_512.png $(BRIDGE_APPIMAGE_OUT)/com.repkap11.repgame.bridge.png
	appimage_build/linuxdeploy-x86_64.AppImage \
		--verbosity=2 \
		--appdir $(BRIDGE_APPIMAGE_OUT)/image \
		--executable $(LINUX_OUT)/release/$(TARGET) \
		--executable $(RT4_BRIDGE_STAGE)/rt4-bridge \
		--desktop-file src/linux/com.repkap11.repgame.bridge.desktop \
		--icon-file $(BRIDGE_APPIMAGE_OUT)/com.repkap11.repgame.bridge.png \
		--exclude-library='libwayland-client.so*' \
		--exclude-library='libwayland-cursor.so*' \
		--exclude-library='libwayland-egl.so*' \
		--exclude-library='libdrm_amdgpu.so*' \
		--exclude-library='libdecor-0.so*'
# rt4-bridge is headless but still links cpal's ALSA backend. linuxdeploy's
# system-library exclusions do not bundle libasound, while the daemon cannot
# even start without it, so include that one direct dependency explicitly.
	@libasound=$$(ldconfig -p | grep 'x86-64' | grep -m1 'libasound\.so\.2' | awk '{print $$NF}'); \
		if [ -n "$$libasound" ]; then cp -aL "$$libasound" $(BRIDGE_APPIMAGE_OUT)/image/usr/lib/; \
		else echo "appimage: WARNING libasound not found — rt4-bridge may not start"; fi
	@if ls $(LINUX_OUT)/cmake-release/gpu/linux/hip/*.o >/dev/null 2>&1; then \
		for soname in libamdhip64 libhsa-runtime64 librocprofiler-register libamd_comgr \
				libelf libnuma libzstd libbsd libmd libffi libhsakmt; do \
			lib=$$(ldconfig -p | grep 'x86-64' | grep -m1 "$$soname\.so\.[0-9]" | awk '{print $$NF}'); \
			if [ -n "$$lib" ]; then \
				cp -aL "$$lib" $(BRIDGE_APPIMAGE_OUT)/image/usr/lib/; \
			elif [ $$soname != libhsakmt ]; then \
				echo "appimage: WARNING $$soname not found — HIP will not work"; \
			fi; \
		done; \
	fi
	rm -f $(BRIDGE_APPIMAGE_OUT)/image/AppRun
	cp src/linux/$(TARGET)BridgeAppRun $(BRIDGE_APPIMAGE_OUT)/image/AppRun
	chmod +x $(BRIDGE_APPIMAGE_OUT)/image/AppRun
	touch $@

$(BRIDGE_APPIMAGE_OUT)/$(BRIDGE_APPIMAGE_NAME): appimage_build $(BRIDGE_APPIMAGE_OUT)/image/.stamp
	VERSION=1 appimage_build/linuxdeploy-x86_64.AppImage \
		--verbosity=2 \
		--desktop-file src/linux/com.repkap11.repgame.bridge.desktop \
		--icon-file $(BRIDGE_APPIMAGE_OUT)/com.repkap11.repgame.bridge.png \
		--appdir $(BRIDGE_APPIMAGE_OUT)/image --output appimage \
		--exclude-library='libwayland-client.so*' \
		--exclude-library='libwayland-cursor.so*' \
		--exclude-library='libwayland-egl.so*' \
		--exclude-library='libdrm_amdgpu.so*' \
		--exclude-library='libdecor-0.so*'
	mv RepGame_2009scape_Bridge-1-x86_64.AppImage $@

clean: clean-appimage-bridge

clean-appimage-bridge:
	rm -rf out/appimage-bridge out/appimage-bridge-portable out/rt4-bridge-bundle

# Terrain-only 2009scape AppImage: same shape as the bridge image above but
# bundles rt4-export-scene + the cache — RepGame spawns it as a child at
# startup (REPGAME_2009SCAPE_SERVER/_CACHE, set by RepGameScapeAppRun), so no
# daemon/polling machinery is needed. No libasound: rt4-export-scene doesn't
# link cpal.
RT4_SCENE_STAGE ?= out/rt4-scene-bundle
TERRAIN_APPIMAGE_OUT ?= out/appimage-terrain
TERRAIN_APPIMAGE_NAME ?= RepGame2009scape-1-x86_64.AppImage

appimage-terrain-host:
	$(MAKE) appimage-terrain-stage
	$(MAKE) appimage-terrain-host-inner LINUX_OUT=out/linux TERRAIN_APPIMAGE_OUT=out/appimage-terrain

appimage-terrain-host-inner: $(TERRAIN_APPIMAGE_OUT)/$(TERRAIN_APPIMAGE_NAME)

appimage-terrain-host-run: appimage-terrain-host
	$(TERRAIN_APPIMAGE_OUT)/$(TERRAIN_APPIMAGE_NAME)

appimage-terrain-portable: | docker-image
	$(MAKE) appimage-terrain-stage
	docker run --network=$(DOCKER_NETWORK) \
		--user $(shell id -u):$(shell id -g) \
		--rm --init \
		-v $(shell pwd):/home/$(shell whoami)/RepGame \
		--privileged \
	repgame make appimage-terrain-host-inner LINUX_OUT=out/linux-portable TERRAIN_APPIMAGE_OUT=out/appimage-terrain-portable

appimage-terrain-portable-run: appimage-terrain-portable
	out/appimage-terrain-portable/$(TERRAIN_APPIMAGE_NAME)

appimage-terrain-portable-deploy: appimage-terrain-portable
	rsync out/appimage-terrain-portable/$(TERRAIN_APPIMAGE_NAME) paul@repkap11.com:/home/paul/website/${TARGET_LOWER}

# The Rust binary is built on the host even for the portable image (the
# Docker image intentionally has no Rust toolchain).
appimage-terrain-stage:
	cargo build --release --manifest-path $(RT4_DIR)/Cargo.toml -p rt4-app --bin rt4-export-scene
	rm -rf $(RT4_SCENE_STAGE)
	mkdir -p $(RT4_SCENE_STAGE)
	cp -aL $(RT4_DIR)/target/release/rt4-export-scene $(RT4_SCENE_STAGE)/rt4-export-scene
	cp -aL $(RT4_DIR)/cache $(RT4_SCENE_STAGE)/cache

$(TERRAIN_APPIMAGE_OUT)/image/.stamp: $(LINUX_OUT)/release/$(TARGET) src/linux/com.repkap11.repgame.scape.desktop src/linux/$(TARGET)ScapeAppRun bitmaps/icons/icon_2009scape.png appimage_build $(RT4_SCENE_STAGE)/rt4-export-scene | out
	rm -rf $(TERRAIN_APPIMAGE_OUT)/image
	mkdir -p $(TERRAIN_APPIMAGE_OUT)/image/usr/share/rt4
	cp -aL $(RT4_SCENE_STAGE)/cache $(TERRAIN_APPIMAGE_OUT)/image/usr/share/rt4/cache
# The icon is the Android bridge flavor's launcher art composited
# (tools/icons/export_bridge.py layers); staged under the app-id name to
# match the desktop file's Icon= key.
	cp bitmaps/icons/icon_2009scape.png $(TERRAIN_APPIMAGE_OUT)/com.repkap11.repgame.scape.png
	appimage_build/linuxdeploy-x86_64.AppImage \
		--verbosity=2 \
		--appdir $(TERRAIN_APPIMAGE_OUT)/image \
		--executable $(LINUX_OUT)/release/$(TARGET) \
		--executable $(RT4_SCENE_STAGE)/rt4-export-scene \
		--desktop-file src/linux/com.repkap11.repgame.scape.desktop \
		--icon-file $(TERRAIN_APPIMAGE_OUT)/com.repkap11.repgame.scape.png \
		--exclude-library='libwayland-client.so*' \
		--exclude-library='libwayland-cursor.so*' \
		--exclude-library='libwayland-egl.so*' \
		--exclude-library='libdrm_amdgpu.so*' \
		--exclude-library='libdecor-0.so*'
	@if ls $(LINUX_OUT)/cmake-release/gpu/linux/hip/*.o >/dev/null 2>&1; then \
		for soname in libamdhip64 libhsa-runtime64 librocprofiler-register libamd_comgr \
				libelf libnuma libzstd libbsd libmd libffi libhsakmt; do \
			lib=$$(ldconfig -p | grep 'x86-64' | grep -m1 "$$soname\.so\.[0-9]" | awk '{print $$NF}'); \
			if [ -n "$$lib" ]; then \
				cp -aL "$$lib" $(TERRAIN_APPIMAGE_OUT)/image/usr/lib/; \
			elif [ $$soname != libhsakmt ]; then \
				echo "appimage: WARNING $$soname not found — HIP will not work"; \
			fi; \
		done; \
	fi
	rm -f $(TERRAIN_APPIMAGE_OUT)/image/AppRun
	cp src/linux/$(TARGET)ScapeAppRun $(TERRAIN_APPIMAGE_OUT)/image/AppRun
	chmod +x $(TERRAIN_APPIMAGE_OUT)/image/AppRun
	touch $@

$(TERRAIN_APPIMAGE_OUT)/$(TERRAIN_APPIMAGE_NAME): appimage_build $(TERRAIN_APPIMAGE_OUT)/image/.stamp
	VERSION=1 appimage_build/linuxdeploy-x86_64.AppImage \
		--verbosity=2 \
		--desktop-file src/linux/com.repkap11.repgame.scape.desktop \
		--icon-file $(TERRAIN_APPIMAGE_OUT)/com.repkap11.repgame.scape.png \
		--appdir $(TERRAIN_APPIMAGE_OUT)/image --output appimage \
		--exclude-library='libwayland-client.so*' \
		--exclude-library='libwayland-cursor.so*' \
		--exclude-library='libwayland-egl.so*' \
		--exclude-library='libdrm_amdgpu.so*' \
		--exclude-library='libdecor-0.so*'
	mv RepGame_2009scape-1-x86_64.AppImage $@

clean: clean-appimage-terrain

clean-appimage-terrain:
	rm -rf out/appimage-terrain out/appimage-terrain-portable out/rt4-scene-bundle

.PHONY: appimage-host appimage-host-run appimage-portable appimage-portable-run appimage-portable-deploy clean-appimage \
	appimage-bridge-host appimage-bridge-host-inner appimage-bridge-host-run appimage-bridge-portable appimage-bridge-portable-run \
	appimage-bridge-portable-deploy appimage-bridge-stage clean-appimage-bridge \
	appimage-terrain-host appimage-terrain-host-inner appimage-terrain-host-run appimage-terrain-portable appimage-terrain-portable-run \
	appimage-terrain-portable-deploy appimage-terrain-stage clean-appimage-terrain
