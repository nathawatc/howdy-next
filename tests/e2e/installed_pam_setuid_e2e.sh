#!/usr/bin/env bash
set -euo pipefail

skip_reason=''
skip() {
	skip_reason=$1
	exit 77
}
fail() {
	printf 'FAIL: %s\n' "$1" >&2
	exit 1
}
as_user() { setpriv --reuid "$selected_uid" --regid "$selected_gid" --init-groups "$@"; }
check_stat() {
	local actual
	actual=$(stat -c "$1" -- "$2") || return 1
	[[ $actual == "$3" ]]
}
validate_opt_directory() {
	local canonical mode
	[[ -d /opt && ! -L /opt ]] || return 1
	canonical=$(realpath -e -- /opt) || return 1
	[[ $canonical == /opt ]] || return 1
	check_stat '%u' /opt 0 || return 1
	mode=$(stat -c '%a' /opt) || return 1
	(((8#$mode & 0022) == 0)) || return 1
	as_user test ! -w /opt || return 1
}
install_only=false
if [[ $# -eq 9 && $9 == --install-only ]]; then
	install_only=true
elif [[ $# -eq 11 ]]; then
	driver=$9 runtime_driver=${10} compare_probe=${11}
	for artifact in "$driver" "$runtime_driver" "$compare_probe"; do
		[[ -f $artifact && -x $artifact ]] || fail "missing executable fixture: $artifact"
	done
else
	fail "expected validators and paths followed by --install-only or three executables"
fi
path_validator=$1 state_verifier=$2 build_dir=$3 raw_install_prefix=$4 raw_pam_dir=$5
raw_helper_dir=$6 raw_config_dir=$7 raw_user_models_dir=$8
[[ -d $build_dir && -f $build_dir/cmake_install.cmake ]] || fail "invalid installation build directory"
[[ -f $path_validator && -x $path_validator ]] || fail "path validator is unavailable"
[[ -f $state_verifier && -x $state_verifier ]] || fail "state verifier is unavailable"
install_prefix=$("$path_validator" --validate-prefix "$raw_install_prefix") || fail "unsafe isolated install prefix"
pam_dir=$("$path_validator" --validate-subdir "$install_prefix" "$raw_pam_dir") || fail "unsafe PAM directory"
helper_dir=$("$path_validator" --validate-subdir "$install_prefix" "$raw_helper_dir") || fail "unsafe helper directory"
config_dir=$("$path_validator" --validate-subdir "$install_prefix" "$raw_config_dir") || fail "unsafe config directory"
user_models_dir=$("$path_validator" --validate-subdir "$install_prefix" "$raw_user_models_dir") || fail "unsafe user-model directory"
unset DESTDIR
unset CMAKE_INSTALL_MODE
source_snapshot='' source_model_snapshot='' cleanup_install_prefix=''
config_masked=false runtime_isolated=false
cleanup_failed() {
	printf 'FAIL: cleanup: %s\n' "$1" >&2
	status=1
}
cleanup() {
	local status=$? canonical snapshot
	trap - EXIT HUP INT TERM
	trap '' PIPE
	set +e
	# An arbitrary failing utility (including cmake --install) cannot request a CTest skip.
	if [[ $status == 77 && -z $skip_reason ]]; then
		printf 'FAIL: unexpected command exit 77\n' >&2
		status=1
	fi
	if $config_masked; then umount /etc/howdy || cleanup_failed /etc/howdy; fi
	if $runtime_isolated; then umount /run || cleanup_failed /run; fi
	if [[ -n $cleanup_install_prefix ]]; then
		if [[ -d $cleanup_install_prefix && ! -L $cleanup_install_prefix ]] \
			&& canonical=$(realpath -e -- "$cleanup_install_prefix") \
			&& [[ $canonical == "$cleanup_install_prefix" ]]; then
			rm -rf -- "$cleanup_install_prefix" || cleanup_failed "$cleanup_install_prefix"
		else
			cleanup_failed "unsafe or missing installation: $cleanup_install_prefix"
		fi
	fi
	for snapshot in "$source_snapshot" "$source_model_snapshot"; do
		[[ -z $snapshot ]] || rm -f -- "$snapshot" || cleanup_failed "$snapshot"
	done
	if [[ $status == 77 ]]; then printf 'SKIP: %s\n' "$skip_reason" || status=1; fi
	exit "$status"
}
trap cleanup EXIT
trap 'exit 128' HUP INT TERM

if [[ ! -v HOWDY_E2E_USER && ! -v SUDO_USER ]]; then
	skip "set HOWDY_E2E_USER or supply a non-root SUDO_USER"
fi
selected_user=${HOWDY_E2E_USER-${SUDO_USER-}}
[[ -n $selected_user ]] || fail "empty selected account"
command -v getent > /dev/null || skip "getent unavailable"
passwd_record=$(getent -- passwd "$selected_user") || fail "cannot resolve selected account"
[[ $passwd_record != *$'\n'* ]] || fail "ambiguous selected account"
IFS=: read -r account_name _ selected_uid selected_gid _ _ _ <<< "$passwd_record"
[[ $account_name == "$selected_user" ]] || fail "selected account name mismatch"
"$state_verifier" --validate-user "$selected_user" "$selected_uid" "$selected_gid" || fail "invalid selected account"
getent group "$selected_gid" > /dev/null || fail "cannot resolve selected account primary group"
[[ $EUID -eq 0 ]] || skip "root privileges required"
for command in setpriv unshare mount umount realpath cmake stat; do
	command -v "$command" > /dev/null || skip "$command unavailable"
done
validate_opt_directory || fail "unsafe /opt directory"
if [[ ! -v HOWDY_E2E_MOUNT_NAMESPACE ]]; then
	if namespace_error=$(LC_ALL=C unshare --mount --propagation private true 2>&1); then
		# A bare 77 from unshare is not a skip. Only cleanup emits the child's skip reason.
		namespace_status=0
		export HOWDY_E2E_MOUNT_NAMESPACE=$$
		namespace_output=$(exec unshare --mount --propagation private bash "$0" "$@") || namespace_status=$?
		if [[ $namespace_status == 77 && $namespace_output == 'SKIP: '?* && $namespace_output != *$'\n'* ]]; then
			skip "${namespace_output#SKIP: }"
		fi
		[[ $namespace_status == 0 ]] || fail "mount namespace harness failed ($namespace_status): $namespace_output"
		[[ -z $namespace_output ]] || printf '%s\n' "$namespace_output"
		exit 0
	else
		namespace_status=$?
		if [[ $namespace_status == 1 && $namespace_error == 'unshare: unshare failed: Operation not permitted' ]]; then
			skip "private mount namespace unavailable: $namespace_error"
		fi
		fail "mount namespace probe failed ($namespace_status): $namespace_error"
	fi
fi
[[ $HOWDY_E2E_MOUNT_NAMESPACE == "$PPID" && -e /proc/$PPID/ns/mnt && -e /proc/self/ns/mnt &&
	! /proc/$PPID/ns/mnt -ef /proc/self/ns/mnt ]] || fail "mount namespace was not isolated"

# An empty runtime root, so the test can show that nothing is staged there any more.
mount -t tmpfs -o mode=0755,nodev,nosuid tmpfs /run || fail "cannot isolate runtime root"
runtime_isolated=true
[[ ! -e /run/howdy && ! -L /run/howdy ]] || fail "isolated runtime root is not initially absent"

[[ ! -e $install_prefix && ! -L $install_prefix ]] || fail "isolated install prefix already exists"
mkdir -m 0755 -- "$install_prefix"
cleanup_install_prefix=$install_prefix
chown 0:0 "$install_prefix"
chmod 0755 "$install_prefix"
created_install_prefix=$(realpath -e -- "$install_prefix") || fail "cannot canonicalize install prefix"
[[ $created_install_prefix == "$install_prefix" && -d $install_prefix && ! -L $install_prefix ]] \
	|| fail "created install prefix changed identity"
check_stat '%u:%g:%a' "$install_prefix" 0:0:755 \
	|| fail "created install prefix is not root:root 0755"
as_user test ! -w "$install_prefix" || fail "selected user can write created install prefix"
cmake --install "$build_dir" > /dev/null || fail "installation failed"

helper=$("$path_validator" --validate-installed "$install_prefix" file "$helper_dir/howdy-auth-helper") || fail "unsafe installed helper"
compare=$("$path_validator" --validate-installed "$install_prefix" file "$helper_dir/howdy-compare") || fail "unsafe installed compare"
module=$("$path_validator" --validate-installed "$install_prefix" file "$pam_dir/pam_howdy.so") || fail "unsafe installed PAM module"
config=$("$path_validator" --validate-installed "$install_prefix" file "$config_dir/config.ini") || fail "unsafe installed config"
models=$("$path_validator" --validate-installed "$install_prefix" directory "$user_models_dir") || fail "unsafe installed user-model directory"
helper_dir=${helper%/*}
pam_dir=${module%/*}
config_dir=${config%/*}
user_models_dir=$models
"$state_verifier" --installed "$helper" "$compare" "$config_dir" "$config" "$models" \
	"$selected_uid" "$selected_gid" || fail "installed file verification failed"
if $install_only; then exit 0; fi
for command in findmnt cmp; do
	command -v "$command" > /dev/null || skip "$command unavailable"
done
"$state_verifier" --configure "$build_dir/generated/install_paths/install_paths/install_paths.hpp" "$config" "$models" "$helper" "$compare" \
	|| fail "compiled paths or config fixture verification failed"
chown 0:0 "$config"
chmod 0640 "$config"
source_model=$user_models_dir/$selected_user.dat
"$state_verifier" --write-model "$source_model" 1 0.1 0.2 || fail "cannot create source model"
chown 0:0 "$source_model"
chmod 0600 "$source_model"
canonical_source_model=$(realpath -e -- "$source_model") || fail "cannot canonicalize source model"
[[ $canonical_source_model == "$source_model" ]] || fail "source model path changed identity"
source_model_metadata=$(stat -c '%u:%g:%a:%h:%d:%i' "$source_model")
source_snapshot=$(mktemp)
source_model_snapshot=$(mktemp)
cp -- "$source_model" "$source_model_snapshot"
cp --preserve=mode,ownership,timestamps "$config" "$source_snapshot"
as_user test ! -r "$config" || fail "protected source config is readable by selected user"
as_user test ! -r "$source_model" || fail "protected source model is readable by selected user"

mount_options=$(findmnt -no OPTIONS --target "$helper") || fail "cannot inspect install filesystem"
[[ -n $mount_options && $mount_options != *$'\n'* ]] || fail "invalid install mount options"
[[ ,$mount_options, != *,nosuid,* ]] || skip "isolated install filesystem is mounted nosuid"
if [[ -e /etc/howdy || -L /etc/howdy ]]; then
	[[ -d /etc/howdy && ! -L /etc/howdy ]] || fail "host /etc/howdy cannot be masked safely"
	masked_config_dir=$(mktemp -d -p "$install_prefix" 'masked host config.XXXXXX')
	chmod 0755 "$masked_config_dir"
	mount --bind "$masked_config_dir" /etc/howdy || fail "cannot mask host Howdy config"
	config_masked=true
fi

probe_status=0
"$state_verifier" --helper-probes "$helper" "$selected_user" "$selected_uid" "$selected_gid" \
	"$config" "$source_model" || probe_status=$?
if [[ $probe_status -eq 77 ]]; then skip "setuid execution blocked by no_new_privs"; fi
[[ $probe_status -eq 0 ]] || fail "direct helper probes failed"

# The production runtime session: through the installed helper as the selected user, and
# in-process as root.
open_runtime() {
	local expected=$1
	as_user "$runtime_driver" --open "$selected_user" "$config" "$user_models_dir" "$expected" \
		> /dev/null || fail "helper runtime session did not report a $expected model"
}
open_runtime ready
"$runtime_driver" --open "$selected_user" "$config" "$user_models_dir" ready > /dev/null \
	|| fail "in-process runtime session did not report a ready model"
mv -- "$source_model" "$source_model.absent"
open_runtime missing
mv -- "$source_model.absent" "$source_model"
chmod 0606 "$source_model"
open_runtime invalid
chmod 0600 "$source_model"

service_dir=$(mktemp -d -p "$install_prefix" 'pam service-ทดสอบ.XXXXXX')
chmod 0755 "$service_dir"
printf 'auth required %s\n' "$module" > "$service_dir/howdy-e2e"
chmod 0644 "$service_dir/howdy-e2e"
sed -i 's/^disabled = true$/disabled = false/' "$config"
mv -- "$source_model" "$source_model.absent"
as_user "$driver" howdy-e2e "$selected_user" "$service_dir" unavailable
mv -- "$source_model.absent" "$source_model"
cat "$source_snapshot" > "$config"

# Exercise the installed PAM, setuid helper, descriptor passing, and compiled compare path
# with a controlled result independent of camera hardware and ONNX model assets.
mv -- "$compare" "$compare.production"
install -o 0 -g 0 -m 0755 -- "$compare_probe" "$compare"
sed -i 's/^disabled = true$/disabled = false/' "$config"
if ! success_output=$(as_user "$driver" howdy-e2e "$selected_user" "$service_dir" success 2>&1); then
	printf '%s\n' "$success_output" >&2
	fail "installed PAM success path failed"
fi
[[ $success_output == $'HOWDY_E2E_COMPARE_PROBE_OK\nPAM_SUCCESS' ]] \
	|| fail "installed compare execution or PAM success marker missing: $success_output"
cat "$source_snapshot" > "$config"
rm -- "$compare"
mv -- "$compare.production" "$compare"
check_stat '%u:%g:%a' "$compare" 0:0:755 || fail "restored compare metadata changed"

as_user "$driver" howdy-e2e "$selected_user" "$service_dir" unavailable
[[ ! -e /run/howdy && ! -L /run/howdy ]] || fail "runtime files were staged under /run/howdy"
cmp -s "$config" "$source_snapshot" || fail "runtime flow changed source config"
cmp -s "$source_model" "$source_model_snapshot" || fail "runtime flow changed source model"
check_stat '%u:%g:%a:%h:%d:%i' "$source_model" "$source_model_metadata" \
	|| fail "runtime flow changed source model metadata or inode"
as_user test ! -r "$source_model" || fail "runtime flow exposed source model to selected user"
check_stat '%u:%g:%a' "$config_dir" 0:0:750 || fail "runtime flow changed config directory"
check_stat '%u:%g:%a' "$config" 0:0:640 || fail "runtime flow changed config permissions"

printf 'Installed module: %s\nInstalled helper: %s\n' "$module" "$helper"
printf 'Selected account: %s (UID %s)\n' "$selected_user" "$selected_uid"
printf 'Helper open: guards, one ready message, read-only descriptors matching the sources\n'
printf 'Runtime session: helper and in-process opens; ready, missing, and invalid models\n'
printf 'Canonical source model: unchanged, protected; nothing staged under /run/howdy\n'
printf 'Installed PAM compare result: PAM_SUCCESS via validated compare probe\n'
printf 'PAM unavailable results: passed\n'
