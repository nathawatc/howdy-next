#!/usr/bin/env bash
# Run the ignored "installed" Rust tests against a throwaway root in private user, mount and PID
# namespaces. Needs subuid/subgid ranges and HOWDY_NEXT_MODEL_DIR; never touches the host system,
# camera, uinput or PAM configuration.
set -euo pipefail

if [[ ${1-} != --inside ]]; then
	cd "$(dirname "${BASH_SOURCE[0]}")/.."
	: "${HOWDY_NEXT_MODEL_DIR:?directory with the pinned ONNX models}"
	# Copy only what this run builds, whatever the caller configured.
	export CARGO_TARGET_DIR=$PWD/target
	CARGO_BUILD_TARGET=$(rustc -vV | sed -n 's/^host: //p')
	export CARGO_BUILD_TARGET
	debug=target/$CARGO_BUILD_TARGET/debug
	stage=$(mktemp -d)
	trap 'rm -rf -- "$stage"' EXIT
	# The fixture root below has the layout of a distribution package.
	cargo xtask dist --models "$HOWDY_NEXT_MODEL_DIR" prefix=/usr
	mv target/dist "$stage/dist"
	export HOWDY_NEXT_INSTALL_prefix=/usr
	cargo build --offline --locked --workspace --bins --lib
	cargo build --offline --locked -p howdy-next-compare --example installed_lockdown
	cp "$debug"/{howdy-next,howdy-next-compare,howdy-next-auth-helper,libpam_howdy_next.so} \
		"$debug/examples/installed_lockdown" "$stage"
	# Cargo prints "Executable unittests src/lib.rs (target/debug/deps/name-hash)".
	test_binary() {
		local path
		path=$(cargo test --color never --offline --locked --no-run "${@:2}" 2>&1 \
			| sed -n 's/^ *Executable .*(\(.*\))$/\1/p')
		cp -- "$path" "$stage/$1"
	}
	test_binary runtime -p howdy-next-runtime --lib
	test_binary helper -p howdy-next-auth-helper --test cli
	test_binary compare -p howdy-next-compare --test entry
	test_binary cli -p howdy-next --bin howdy-next
	test_binary pam -p howdy-next-pam --lib
	test_binary storage -p howdy-next-storage --lib
	unshare --user --map-root-user --map-auto --mount --pid --fork --kill-child \
		bash tools/installed_tests.sh --inside "$stage" "$HOWDY_NEXT_MODEL_DIR"
	exit
fi

stage=$2 models=$3 root=/mnt failed=0
libexec=$root/usr/libexec/howdy-next
users=$root/var/lib/howdy-next/user-models
config=$root/etc/howdy-next/config.toml

mount -t tmpfs -o mode=0755 tmpfs "$root"
umask 022
mkdir -p "$root"/{t,run,etc/howdy-next,proc,dev/{pts,shm}} "$users" "$libexec" \
	"$root"/usr/{bin,lib,share/howdy-next/models}
mkdir -m1777 "$root/tmp"
chmod 1777 "$root/dev/shm"
chmod 0700 "$users"
ln -s usr/bin "$root/bin"
ln -s usr/lib "$root/lib"
ln -s usr/lib64 "$root/lib64"
mount --bind /usr/bin "$root/usr/bin"
mount --bind /usr/lib "$root/usr/lib"
# On Debian and Fedora this is a separate directory with the program loader.
if [[ -d /usr/lib64 && ! -L /usr/lib64 ]]; then
	mkdir "$root/usr/lib64"
	mount --bind /usr/lib64 "$root/usr/lib64"
else
	ln -s lib "$root/usr/lib64"
fi
for node in null zero full urandom tty; do
	touch "$root/dev/$node"
	mount --bind "/dev/$node" "$root/dev/$node"
done
mount -t devpts -o newinstance,ptmxmode=0666 devpts "$root/dev/pts"
ln -s pts/ptmx "$root/dev/ptmx"
mount -t proc proc "$root/proc"

uid=1000
{
	printf 'root:x:0:0::/:/bin/sh\nnobody:x:65534:65534::/:/bin/false\n'
	for name in ready missing empty public foreign; do
		printf '%s:x:%d:%d::/:/bin/sh\n' "$name" "$uid" "$uid"
		uid=$((uid + 1))
	done
} > "$root/etc/passwd"
printf 'root:x:0:\nnobody:x:65534:\n' > "$root/etc/group"
printf 'passwd: files\ngroup: files\n' > "$root/etc/nsswitch.conf"

find "$stage" -maxdepth 1 -type f -exec install -m0755 -t "$root/t" {} +
install -m4755 "$stage/howdy-next-auth-helper" "$libexec"
install -m0755 "$stage/libpam_howdy_next.so" "$root/pam_howdy_next.so"
install -m0755 "$stage/installed_lockdown" "$root/lockdown"

enrollment() { printf '%s/%s.bin' "$users" "$(printf %s "$1" | b2sum | cut -d' ' -f1)"; }
for name in ready root public foreign; do
	install -m0600 <(printf fixture) "$(enrollment "$name")"
done
install -m0600 /dev/null "$(enrollment empty)"
install -m0600 /dev/null "$users/.writers.lock"
chmod 0644 "$(enrollment public)"
chown 1000:1000 "$(enrollment foreign)"

# run LABEL TEST_NAME COMMAND...: the command receives the exact ignored test as final arguments.
run() {
	local label=$1 name=$2 output
	shift 2
	if output=$(chroot "$root" /usr/bin/env -i PATH=/usr/bin "$@" --ignored --exact "$name" 2>&1) \
		&& [[ $output == *'1 passed'* ]]; then
		printf 'pass %s\n' "$label"
	else
		printf 'FAIL %s\n%s\n' "$label" "$output"
		failed=1
	fi
}
as() { printf '/usr/bin/setpriv --reuid %d --regid %d --clear-groups' "$1" "$1"; }

printf '[video]\n' > "$config"
run runtime tests::installed_root_and_helper_agree /t/runtime
for case in root:0:ready ready:1000:ready missing:1001:missing empty:1002:invalid \
	public:1003:invalid foreign:1004:invalid; do
	IFS=: read -r name uid state <<< "$case"
	# shellcheck disable=SC2046 # setpriv arguments are fixed words
	run "helper-$name" installed_helper_executable_matrix "HOWDY_NEXT_HELPER_USER=$name" \
		"HOWDY_NEXT_HELPER_EXPECT=$state" $(as "$uid") /t/helper
done
# A private file does not make up for a directory that others may enter.
chmod 0750 "$users"
# shellcheck disable=SC2046
run helper-open-directory installed_helper_executable_matrix HOWDY_NEXT_HELPER_USER=ready \
	HOWDY_NEXT_HELPER_EXPECT=invalid $(as 1000) /t/helper
chmod 0700 "$users"

run compare-missing-assets missing_assets_prevent_camera_preparation /t/compare
install -m0644 "$models"/{face_detection_yunet_2026may,MobileFaceNet}.onnx \
	"$root/usr/share/howdy-next/models"
run compare-startup installed_startup_failures_prevent_inference /t/compare
run compare-missing-camera installed_worker_reports_a_missing_camera /t/compare
run preview-privileges preview::tests::isolated_preview_capture_drops_privileges /t/cli

printf 'core.abort_if_lid_closed = false\n' > "$config"
good=$(< "$config")
session=tests::installed_session
# shellcheck disable=SC2046
run pam-session-root "$session" $(as 0) /t/pam
# shellcheck disable=SC2046
run pam-session-user "$session" $(as 1000) /t/pam
# shellcheck disable=SC2046
run pam-session-reaping-host "$session" EXPECT_HOST_REAP=1 /usr/bin/env --ignore-signal=CHLD \
	$(as 1000) /t/pam

if [[ $(locale -a) == *th_TH.utf8* ]]; then
	install -Dm0644 "$stage/dist/th.mo" "$root/usr/share/locale/th/LC_MESSAGES/howdy-next.mo"
	run pam-thai-message abi::messages::tests::installed_catalog_translates_messages \
		LC_ALL=th_TH.UTF-8 /t/pam
else
	echo 'skip pam-thai-message: the th_TH.UTF-8 locale is not generated'
fi

# Classic BPF: deny nanosleep and any ppoll of one descriptor with EPERM, allow the rest. Rust polls
# its three standard descriptors at startup, on ARM and RISC-V through ppoll, and aborts if denied.
case $(uname -m) in
	x86_64) ppoll='\x0f\x01' nanosleep='\x23\x00' fsync='\x4a\x00' seccomp='\x3d\x01' ;;
	aarch64 | riscv64) ppoll='\x49\x00' nanosleep='\x65\x00' fsync='\x52\x00' seccomp='\x15\x01' ;;
	*) echo 'unsupported architecture' >&2 && exit 1 ;;
esac
printf '%b' '\x20\0\0\0\0\0\0\0' "\x15\0\0\x02$ppoll\0\0" \
	'\x20\0\0\0\x18\0\0\0' '\x15\0\x02\x01\x01\0\0\0' "\x15\0\x01\0$nanosleep\0\0" \
	'\x06\0\0\0\0\0\xff\x7f' '\x06\0\0\0\x01\0\x05\0' > "$root/deny.bpf"
run pam-denied-waits tests::denied_host_waits_prevent_launch \
	/usr/bin/setpriv --no-new-privs --seccomp-filter /deny.bpf /t/pam

# Deny one system call with EPERM.
deny() {
	printf '%b' '\x20\0\0\0\0\0\0\0' "\x15\0\0\x01$1\0\0" \
		'\x06\0\0\0\x01\0\x05\0' '\x06\0\0\0\0\0\xff\x7f' > "$root/deny.bpf"
}
deny "$fsync"
run storage-denied-sync tests::installed_changes_report_a_failed_sync \
	/usr/bin/setpriv --no-new-privs --seccomp-filter /deny.bpf /t/storage
# Without its own filter the worker must stop before the camera delivers a frame.
deny "$seccomp"
status=0
chroot "$root" /usr/bin/setpriv --no-new-privs --seccomp-filter /deny.bpf /lockdown || status=$?
if [[ $status == 12 ]]; then
	echo 'pass compare-denied-filter'
else
	echo "FAIL compare-denied-filter: exit status $status"
	failed=1
fi

# Commands must notice an enrollment they cannot read: `add` before it asks for a label, `list`
# instead of showing none. `test` only warns.
reads() {
	local label=$1 expected=$2 output
	shift 2
	output=$(chroot "$root" /t/howdy-next "$@" -U ready 2>&1 < /dev/null) \
		&& output="exit status 0: $output"
	# shellcheck disable=SC2053 # a pattern
	if [[ $output == $expected ]]; then
		printf 'pass %s\n' "$label"
	else
		printf 'FAIL %s\n%s\n' "$label" "$output"
		failed=1
	fi
}
printf 'video.device_path = "/dev/video9"\n' > "$config"
damaged='howdy-next: malformed enrollment data'
reads add-damaged "$damaged" add
reads list-damaged "$damaged" list
reads test-damaged "${damaged/:/: comparison disabled:}*configured camera not found*" test --snapshot /tmp/shot.jpg
printf '%s\n' "$good" > "$config"

fixture() {
	# Answer only if PAM passed the right argument and descriptors.
	cat > "$libexec/howdy-next-compare" << EOF
#!/bin/sh
fd=/proc/self/fd
test "\$*" = --compare && test -S \$fd/2 && test -S \$fd/3 && ! test \$fd/2 -ef \$fd/3 &&
	/usr/bin/cmp -s \$fd/4 /etc/howdy-next/config.toml &&
	test "\$(/usr/bin/cat \$fd/5)" = fixture && exit $1
exit 99
EOF
	chmod 0755 "$libexec/howdy-next-compare"
}
stack=abi::tests::installed_module_follows_the_comparison
run pam-stack-missing "$stack" EXPECT_COMPARE_EXIT=missing /t/pam
run pam-ssh-process "$stack" EXPECT_COMPARE_EXIT=ssh-process SSH_CONNECTION= /t/pam
run pam-ssh-pam "$stack" EXPECT_COMPARE_EXIT=ssh-pam /t/pam
# Another account runs a setuid program such as su. The helper would refuse it, so root opens the files.
run pam-setuid-caller "$stack" EXPECT_COMPARE_EXIT=ssh-process SSH_CONNECTION= \
	/usr/bin/setpriv --ruid 1001 /t/pam
printf '[core]\ndisabled = 1\n' > "$config"
run pam-stack-invalid-config "$stack" EXPECT_COMPARE_EXIT=invalid-config /t/pam
printf '%s\n' "$good" > "$config"

# pam_exec passes the token on stdin without a newline.
install -m0755 <(printf '#!/bin/sh\nexec 3<&0\nprintf fixture-secret | cmp -s - /proc/self/fd/3\n') \
	"$root/verify"
# Answer prompts on a private controlling terminal, unless a match should interrupt them.
cat > "$root/answer" << 'EOF'
#!/usr/bin/bash
answers=(fixture-secret wrong-secret) count=0
coproc TTY { exec script -qefc "$(printf '%q ' "$@")" /dev/null; }
pid=$TTY_PID
exec 5<&"${TTY[0]}" 6>&"${TTY[1]}"
while IFS= read -r -d: -u5 text || { printf '%s' "$text" && false; }; do
  printf '%s:' "$text"
  if [[ $text == *Password && $EXPECT_COMPARE_EXIT != match ]]; then
    printf '%s\n' "${answers[count++ % 2]}" >&6
  fi
done
wait "$pid"
EOF
chmod 0755 "$root/answer"
prompt=abi::tests::prompt_integration::installed_prompt_token_flow
for case in 0:match 16:invalid-storage; do
	fixture "${case%:*}"
	run "pam-stack-${case#*:}" "$stack" "EXPECT_COMPARE_EXIT=${case#*:}" /t/pam
	run "pam-prompt-${case#*:}" "$prompt" HOWDY_PAM_CHROOT=1 "EXPECT_COMPARE_EXIT=${case#*:}" \
		/usr/bin/timeout 60 /answer /t/pam --nocapture
done

# Both messages, then none.
fixture 0
for case in 2:detection_notice 0:no_confirmation; do
	printf '%s\ncore.%s = true\n' "$good" "${case#*:}" > "$config"
	run "pam-${case#*:}" "$stack" EXPECT_COMPARE_EXIT=match "EXPECT_MESSAGES=${case%:*}" /t/pam
done
printf '%s\n' "$good" > "$config"

# The real worker must reject the undecodable fixture enrollment.
install -m0755 "$stage/howdy-next-compare" "$libexec"
run pam-real-compare "$stack" EXPECT_COMPARE_EXIT=invalid-storage /t/pam

# The packaged release build installs with the expected modes, keeps an edited config and
# enrollments, and refuses a configuration the programs reject before changing anything.
(
	export DESTDIR=$root/staged LC_ALL=C
	xtask=$stage/dist/xtask
	mkdir -p "$DESTDIR/etc/howdy-next"
	ln -s /dev/null "$DESTDIR/etc/howdy-next/config.toml"
	if "$xtask" install 2> /dev/null || [[ -e $DESTDIR/usr ]]; then
		echo 'FAIL install-symlinked-config'
		exit 1
	fi
	rm -r -- "$DESTDIR"
	(umask 077 && "$xtask" install > /dev/null)
	cp -- "$DESTDIR/etc/howdy-next/config.toml" "$config"
	# Only the camera is missing from the packaged configuration.
	result=$(chroot "$root" /t/howdy-next test 2>&1 || true)
	[[ $result == 'howdy-next: no camera configured'* ]] || { echo "FAIL install-config: $result" && exit 1; }
	echo '# edited' >> "$DESTDIR/etc/howdy-next/config.toml"
	touch "$DESTDIR/var/lib/howdy-next/user-models/kept.bin"
	lock=$(stat -c %i "$DESTDIR/var/lib/howdy-next/user-models/.writers.lock")
	"$xtask" install > /dev/null
	[[ $(tail -n1 "$DESTDIR/etc/howdy-next/config.toml") == '# edited' ]]
	cd "$DESTDIR"
	[[ -e var/lib/howdy-next/user-models/kept.bin ]]
	[[ $(stat -c %i var/lib/howdy-next/user-models/.writers.lock) == "$lock" ]]
	[[ -z $(find . -name '*.new') && -z $(find usr -type d ! -perm 0755) ]]
	diff <(stat -c '%a %n' etc/howdy-next{,/config.toml} \
		var/lib/howdy-next{,/user-models,/user-models/.writers.lock} \
		usr/bin/howdy-next usr/libexec/howdy-next/* usr/lib/security/* \
		usr/share/howdy-next/models/* usr/share/locale/*/LC_MESSAGES/* \
		usr/share/man/*/* usr/share/licenses/howdy-next/* \
		usr/share/{bash-completion/completions,zsh/site-functions,fish/vendor_completions.d}/* \
		usr/lib/systemd/system/*/*) - << 'EOF'
750 etc/howdy-next
640 etc/howdy-next/config.toml
755 var/lib/howdy-next
700 var/lib/howdy-next/user-models
600 var/lib/howdy-next/user-models/.writers.lock
755 usr/bin/howdy-next
4755 usr/libexec/howdy-next/howdy-next-auth-helper
755 usr/libexec/howdy-next/howdy-next-compare
755 usr/lib/security/pam_howdy_next.so
644 usr/share/howdy-next/models/MobileFaceNet.onnx
644 usr/share/howdy-next/models/face_detection_yunet_2026may.onnx
644 usr/share/locale/ru/LC_MESSAGES/howdy-next.mo
644 usr/share/locale/th/LC_MESSAGES/howdy-next.mo
644 usr/share/locale/vi/LC_MESSAGES/howdy-next.mo
644 usr/share/man/man1/howdy-next.1
644 usr/share/man/man5/howdy-next.toml.5
644 usr/share/man/man8/pam_howdy_next.8
644 usr/share/licenses/howdy-next/LICENSE
644 usr/share/licenses/howdy-next/MOBILEFACENET-APACHE-2.0.txt
644 usr/share/licenses/howdy-next/THIRD_PARTY_NOTICES.md
644 usr/share/licenses/howdy-next/YUNET-MIT.txt
644 usr/share/bash-completion/completions/howdy-next
644 usr/share/zsh/site-functions/_howdy-next
644 usr/share/fish/vendor_completions.d/howdy-next.fish
644 usr/lib/systemd/system/polkit-agent-helper@.service.d/10-howdy-next.conf
EOF
	grep -Eq '^\.TH .*[0-9]{4}-[0-9]{2}-[0-9]{2}' usr/share/man/man1/howdy-next.1
	usr/bin/howdy-next completions zsh | cmp - usr/share/zsh/site-functions/_howdy-next
	"$xtask" uninstall > /dev/null
	[[ ! -e usr/lib/systemd/system/polkit-agent-helper@.service.d ]]
	[[ -z $(find usr ! -type d) && -e var/lib/howdy-next/user-models/kept.bin ]]
	[[ $(tail -n1 etc/howdy-next/config.toml) == '# edited' ]]
)
echo 'pass install'

# The module exports exactly the six Linux-PAM hooks.
exports=$(nm -D --defined-only -f posix "$stage/libpam_howdy_next.so" | cut -d' ' -f1 | sort | xargs)
hooks='pam_sm_acct_mgmt pam_sm_authenticate pam_sm_chauthtok pam_sm_close_session'
if [[ $exports == "$hooks pam_sm_open_session pam_sm_setcred" ]]; then
	echo 'pass pam-exports'
else
	printf 'FAIL pam-exports\n%s\n' "$exports"
	failed=1
fi
exit "$failed"
