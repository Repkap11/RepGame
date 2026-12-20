#Used to install platform build tools on linux host

# Host-built AppImage (not portable — uses your host's glibc and libs)
appimage-host: $(APPIMAGE_OUT)/$(TARGET)-1-x86_64.AppImage

appimage-host-run: appimage-host
	$(APPIMAGE_OUT)/$(TARGET)-1-x86_64.AppImage

# Portable AppImage built inside Docker (Ubuntu 24.04, glibc 2.38 floor)
# Uses separate output dirs (out/linux-portable, out/appimage-portable) so
# host and Docker artifacts don't clobber each other.
appimage-portable: | docker-image
	docker run \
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

.PHONY: appimage-host appimage-host-run appimage-portable appimage-portable-run appimage-portable-deploy clean-appimage
