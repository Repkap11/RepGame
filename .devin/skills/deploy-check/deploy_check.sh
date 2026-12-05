#!/usr/bin/env bash
# Build everything `make deploy` ships — without rsyncing anything — and
# sanity-check each artifact. Each platform builds in its own `make`
# invocation (each already runs --jobs=nproc) and a failure doesn't stop the
# rest, so one run reports every broken platform.
#
#   deploy_check.sh                     # all deploy platforms
#   deploy_check.sh windows android     # just these
#
# Logs: /tmp/repgame/deploy-check/<target>.log, summary on stdout.
set -u
cd "$(git -C "$(dirname "$0")" rev-parse --show-toplevel)" || exit 2

ALL_TARGETS=(linux server windows wasm android appimage-portable)
TARGETS=("$@")
[ $# -gt 0 ] || TARGETS=("${ALL_TARGETS[@]}")
LOG_DIR=/tmp/repgame/deploy-check
mkdir -p "$LOG_DIR"

# Guard against `make deploy` growing a platform this list doesn't know.
expected_rsyncs=${#ALL_TARGETS[@]}
actual_rsyncs=$(make -n deploy 2>/dev/null | grep -c '^rsync ')
if [ "$actual_rsyncs" != "$expected_rsyncs" ]; then
	echo "WARNING: 'make -n deploy' has $actual_rsyncs rsync lines, deploy_check.sh knows $expected_rsyncs:"
	make -n deploy 2>/dev/null | grep '^rsync '
fi

artifact_of() {
	case $1 in
	linux) echo out/linux/release/RepGame ;;
	server) echo out/server/RepGameServer ;;
	windows) echo out/windows/RepGame.exe ;;
	wasm) echo out/wasm/delivery/RepGame.wasm ;;
	android) echo android/app/build/outputs/apk/release/RepGame-release.apk ;;
	appimage-portable) echo out/appimage-portable/RepGame-1-x86_64.AppImage ;;
	*) echo "" ;;
	esac
}

# Prints problems (one per line); empty output = artifact looks deployable.
check_artifact() {
	local t=$1 a=$2
	[ -s "$a" ] || { echo "missing artifact $a"; return; }
	case $t in
	linux | server)
		file -b "$a" | grep -q 'ELF 64-bit.*x86-64' || echo "not an x86-64 ELF: $(file -b "$a")" ;;
	windows)
		file -b "$a" | grep -q 'PE32+' || echo "not a PE32+ exe: $(file -b "$a")"
		# The exe must be self-contained: only DLLs that ship with Windows.
		local bad
		bad=$(x86_64-w64-mingw32-objdump -p "$a" | sed -n 's/.*DLL Name: //p' |
			grep -iE 'libstdc|libgcc|winpthread|sdl|glew|zlib|libssp' | tr '\n' ' ')
		[ -z "$bad" ] || echo "imports non-system DLLs: $bad" ;;
	wasm)
		local f
		for f in RepGame.js RepGame.wasm RepGame.data index.html index.js index.css reset.css icon.png; do
			[ -s "out/wasm/delivery/$f" ] || echo "missing out/wasm/delivery/$f"
		done ;;
	android)
		local abis
		abis=$(unzip -l "$a" | grep -c 'lib/.*/libRepGameAndroid.so')
		[ "$abis" -ge 1 ] || echo "APK has no libRepGameAndroid.so" ;;
	appimage-portable)
		[ -x "$a" ] || echo "AppImage not executable"
		local glibc
		glibc=$(objdump -T out/linux-portable/release/RepGame 2>/dev/null | grep -o 'GLIBC_[0-9.]*' | sort -uV | tail -1)
		echo "info: portable binary needs $glibc" ;;
	esac
}

declare -A STATUS NOTES SECS
for t in "${TARGETS[@]}"; do
	a=$(artifact_of "$t")
	[ -n "$a" ] || { echo "unknown target $t (known: ${ALL_TARGETS[*]})"; exit 2; }
	before=$(stat -c %Y "$a" 2>/dev/null || echo 0)
	log=$LOG_DIR/$t.log
	echo "=== make $t  (log: $log)"
	start=$(date +%s)
	if make "$t" >"$log" 2>&1; then
		STATUS[$t]=OK
	else
		STATUS[$t]=FAIL
		grep -nE 'error|Error|FAILED|undefined reference|fatal' "$log" | head -15
	fi
	SECS[$t]=$(($(date +%s) - start))
	problems=$(check_artifact "$t" "$a")
	if grep -v '^info:' <<<"$problems" | grep -q .; then
		[ "${STATUS[$t]}" = OK ] && STATUS[$t]=BAD_ARTIFACT
	fi
	after=$(stat -c %Y "$a" 2>/dev/null || echo 0)
	fresh="unchanged"
	[ "$after" != "$before" ] && fresh="rebuilt"
	[ "${STATUS[$t]}" = FAIL ] && fresh="-"
	NOTES[$t]="$fresh${problems:+; $(tr '\n' ';' <<<"$problems")}"
done

echo
echo "=== deploy-check summary"
rc=0
for t in "${TARGETS[@]}"; do
	printf '%-18s %-12s %5ss  %s\n' "$t" "${STATUS[$t]}" "${SECS[$t]}" "${NOTES[$t]}"
	[ "${STATUS[$t]}" = OK ] || rc=1
done
exit $rc
