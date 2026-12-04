#include "support/invoking_user.hpp"
#include "support/passwd_lookup.hpp"
#include "test/internal.hpp"
#include "test_cli_gui_probe.hpp"
#include "test_support.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <stdlib.h>
#include <unistd.h>

#include <sys/types.h>
#include <sys/wait.h>

namespace {

	using howdy::native::InvokingUser;
	using howdy::native::test_cli_internal::PrepareInvokingGuiEnvironment;
	using howdy::test::Expect;
	using howdy::test::StreamRedirect;

	constexpr gid_t kRootGid = 42;

	auto RootGroups() -> std::vector<gid_t> {
		return {0, 7};
	}

	struct FakeGuiProbeCredentials {
		bool                     active               = false;
		uid_t                    euid                 = 0;
		gid_t                    egid                 = kRootGid;
		std::vector<gid_t>       groups               = RootGroups();
		bool                     fail_getgroups       = false;
		bool                     fail_initgroups      = false;
		bool                     fail_setegid_switch  = false;
		bool                     fail_seteuid_switch  = false;
		bool                     fail_seteuid_restore = false;
		bool                     fail_setegid_restore = false;
		bool                     fail_setgroups       = false;
		bool                     ignore_seteuid_user  = false;
		bool                     ignore_setegid_user  = false;
		int                      probe_calls          = 0;
		uid_t                    probe_observed_euid  = 0;
		gid_t                    probe_observed_egid  = 0;
		std::vector<gid_t>       probe_observed_groups;
		std::vector<std::string> sequence;
	};

	auto State() -> FakeGuiProbeCredentials & {
		static FakeGuiProbeCredentials state;
		return state;
	}

	class ScopedFakeGuiProbeCredentials final {
	public:
		explicit ScopedFakeGuiProbeCredentials(FakeGuiProbeCredentials initial = {}) {
			initial.active = true;
			State()        = std::move(initial);
		}

		ScopedFakeGuiProbeCredentials(const ScopedFakeGuiProbeCredentials &) = delete;
		auto operator=(const ScopedFakeGuiProbeCredentials &)
		    -> ScopedFakeGuiProbeCredentials &                          = delete;
		ScopedFakeGuiProbeCredentials(ScopedFakeGuiProbeCredentials &&) = delete;
		auto operator=(ScopedFakeGuiProbeCredentials &&)
		    -> ScopedFakeGuiProbeCredentials & = delete;

		~ScopedFakeGuiProbeCredentials() {
			State() = FakeGuiProbeCredentials{};
		}
	};

	class ScopedWrapperEnv final {
	public:
		explicit ScopedWrapperEnv(std::optional<uid_t> pkexec_uid) {
			Save(howdy::native::kSudoUserEnvironmentVariable, saved_sudo_user_);
			Save(howdy::native::kSudoUidEnvironmentVariable, saved_sudo_uid_);
			Save(howdy::native::kSudoGidEnvironmentVariable, saved_sudo_gid_);
			Save(howdy::native::kDoasUserEnvironmentVariable, saved_doas_user_);
			Save(howdy::native::kPkexecUidEnvironmentVariable, saved_pkexec_uid_);
			(void)unsetenv(howdy::native::kSudoUserEnvironmentVariable);
			(void)unsetenv(howdy::native::kSudoUidEnvironmentVariable);
			(void)unsetenv(howdy::native::kSudoGidEnvironmentVariable);
			(void)unsetenv(howdy::native::kDoasUserEnvironmentVariable);
			if (pkexec_uid.has_value()) {
				const auto value = std::to_string(*pkexec_uid);
				(void)setenv(howdy::native::kPkexecUidEnvironmentVariable, value.c_str(), 1);
			} else {
				(void)unsetenv(howdy::native::kPkexecUidEnvironmentVariable);
			}
		}

		ScopedWrapperEnv(const ScopedWrapperEnv &)                     = delete;
		auto operator=(const ScopedWrapperEnv &) -> ScopedWrapperEnv & = delete;
		ScopedWrapperEnv(ScopedWrapperEnv &&)                          = delete;
		auto operator=(ScopedWrapperEnv &&) -> ScopedWrapperEnv &      = delete;

		~ScopedWrapperEnv() {
			Restore(howdy::native::kSudoUserEnvironmentVariable, saved_sudo_user_);
			Restore(howdy::native::kSudoUidEnvironmentVariable, saved_sudo_uid_);
			Restore(howdy::native::kSudoGidEnvironmentVariable, saved_sudo_gid_);
			Restore(howdy::native::kDoasUserEnvironmentVariable, saved_doas_user_);
			Restore(howdy::native::kPkexecUidEnvironmentVariable, saved_pkexec_uid_);
		}

	private:
		static void Save(const char *name, std::optional<std::string> &slot) {
			if (const char *value = std::getenv(name); value != nullptr) {
				slot = value;
			}
		}

		static void Restore(const char *name, const std::optional<std::string> &slot) {
			if (slot.has_value()) {
				(void)setenv(name, slot->c_str(), 1);
			} else {
				(void)unsetenv(name);
			}
		}

		std::optional<std::string> saved_sudo_user_;
		std::optional<std::string> saved_sudo_uid_;
		std::optional<std::string> saved_sudo_gid_;
		std::optional<std::string> saved_doas_user_;
		std::optional<std::string> saved_pkexec_uid_;
	};

	auto Fail(int error_number) -> int {
		errno = error_number;
		return -1;
	}

	auto IsRestored(const FakeGuiProbeCredentials &state) -> bool {
		return state.euid == 0 && state.egid == kRootGid && state.groups == RootGroups();
	}

	auto ResolveNonRootPasswdUser() -> std::optional<howdy::native::PasswdRecord> {
		if (const uid_t current = getuid(); current != 0) {
			if (auto entry = howdy::native::LookupPasswdByUid(current);
			    entry && !entry->name.empty()) {
				return entry;
			}
		}
		if (auto nobody = howdy::native::LookupPasswdByName("nobody");
		    nobody && nobody->uid != 0 && !nobody->name.empty()) {
			return nobody;
		}
		return std::nullopt;
	}

	void RecordingProbe(const InvokingUser & /*user*/) {
		auto &state = State();
		++state.probe_calls;
		state.probe_observed_euid   = state.euid;
		state.probe_observed_egid   = state.egid;
		state.probe_observed_groups = state.groups;
		state.sequence.emplace_back("probe");
	}

	void ThrowingProbe(const InvokingUser &user) {
		RecordingProbe(user);
		throw std::runtime_error("injected GUI probe failure");
	}

}  // namespace

// GNU ld requires these exact symbol names for syscall interposition.
// NOLINTBEGIN(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
extern "C" auto __real_geteuid() -> uid_t;
extern "C" auto __wrap_geteuid() -> uid_t;
extern "C" auto __real_getegid() -> gid_t;
extern "C" auto __wrap_getegid() -> gid_t;
extern "C" auto __real_getgroups(int size, gid_t *list) -> int;
extern "C" auto __wrap_getgroups(int size, gid_t *list) -> int;
extern "C" auto __wrap___getgroups_chk(int size, gid_t *list, size_t listlen) -> int;
extern "C" auto __real_setgroups(size_t size, const gid_t *list) -> int;
extern "C" auto __wrap_setgroups(size_t size, const gid_t *list) -> int;
extern "C" auto __real_initgroups(const char *user, gid_t group) -> int;
extern "C" auto __wrap_initgroups(const char *user, gid_t group) -> int;
extern "C" auto __real_setegid(gid_t gid) -> int;
extern "C" auto __wrap_setegid(gid_t gid) -> int;
extern "C" auto __real_seteuid(uid_t uid) -> int;
extern "C" auto __wrap_seteuid(uid_t uid) -> int;

extern "C" auto __wrap_geteuid() -> uid_t {
	const auto &state = State();
	if (!state.active) {
		return __real_geteuid();
	}
	return state.euid;
}

extern "C" auto __wrap_getegid() -> gid_t {
	const auto &state = State();
	if (!state.active) {
		return __real_getegid();
	}
	return state.egid;
}

extern "C" auto __wrap_getgroups(int size, gid_t *list) -> int {
	auto &state = State();
	if (!state.active) {
		return __real_getgroups(size, list);
	}
	if (state.fail_getgroups) {
		return Fail(EIO);
	}
	if (size == 0) {
		return static_cast<int>(state.groups.size());
	}
	if (static_cast<std::size_t>(size) < state.groups.size()) {
		return Fail(EINVAL);
	}
	std::ranges::copy(state.groups, std::span(list, static_cast<std::size_t>(size)).begin());
	return static_cast<int>(state.groups.size());
}

extern "C" auto __wrap___getgroups_chk(int size, gid_t *list, size_t /*listlen*/) -> int {
	return __wrap_getgroups(size, list);
}

extern "C" auto __wrap_setgroups(size_t size, const gid_t *list) -> int {
	auto &state = State();
	if (!state.active) {
		return __real_setgroups(size, list);
	}
	state.sequence.emplace_back("setgroups_restore");
	if (state.euid != 0) {
		return Fail(EPERM);
	}
	if (state.fail_setgroups) {
		return Fail(EIO);
	}
	const std::span values(list, size);
	state.groups.assign(values.begin(), values.end());
	return 0;
}

extern "C" auto __wrap_initgroups(const char *user, gid_t group) -> int {
	auto &state = State();
	if (!state.active) {
		return __real_initgroups(user, group);
	}
	state.sequence.emplace_back("initgroups_switch");
	if (state.euid != 0) {
		return Fail(EPERM);
	}
	if (state.fail_initgroups) {
		return Fail(EIO);
	}
	state.groups = {group};
	return 0;
}

extern "C" auto __wrap_setegid(gid_t gid) -> int {
	auto &state = State();
	if (!state.active) {
		return __real_setegid(gid);
	}
	const bool restoring = gid == kRootGid;
	state.sequence.emplace_back(restoring ? "setegid_restore" : "setegid_switch");
	if (state.euid != 0) {
		return Fail(EPERM);
	}
	if ((restoring && state.fail_setegid_restore) || (!restoring && state.fail_setegid_switch)) {
		return Fail(EIO);
	}
	if (restoring || !state.ignore_setegid_user) {
		state.egid = gid;
	}
	return 0;
}

extern "C" auto __wrap_seteuid(uid_t uid) -> int {
	auto &state = State();
	if (!state.active) {
		return __real_seteuid(uid);
	}
	const bool restoring = uid == 0;
	state.sequence.emplace_back(restoring ? "seteuid_restore" : "seteuid_switch");
	if ((restoring && state.fail_seteuid_restore) || (!restoring && state.fail_seteuid_switch)) {
		return Fail(EIO);
	}
	if (restoring || !state.ignore_seteuid_user) {
		state.euid = uid;
	}
	return 0;
}

// NOLINTEND(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)

auto RunGuiProbeTests() -> bool {
	const auto invoking = ResolveNonRootPasswdUser();
	bool       ok = Expect(invoking.has_value(), "resolve non-root passwd user for GUI probe");
	if (!invoking) {
		return false;
	}

	// Non-root caller skips the probe without switching credentials.
	{
		FakeGuiProbeCredentials initial;
		initial.euid = invoking->uid;
		const ScopedFakeGuiProbeCredentials guard(initial);
		const ScopedWrapperEnv              env(invoking->uid);
		const auto                          error = PrepareInvokingGuiEnvironment(RecordingProbe);
		ok &= Expect(!error.has_value() && State().probe_calls == 0 && State().sequence.empty(),
		             "non-root caller skips GUI probe");
	}

	// Root caller without wrapper identity skips the probe.
	{
		const ScopedFakeGuiProbeCredentials guard;
		const ScopedWrapperEnv              env(std::nullopt);
		const auto                          error = PrepareInvokingGuiEnvironment(RecordingProbe);
		ok &= Expect(!error.has_value() && State().probe_calls == 0 && State().sequence.empty(),
		             "root caller without invoking identity skips GUI probe");
	}

	// Missing probe callback fails closed before switching credentials.
	{
		const ScopedFakeGuiProbeCredentials guard;
		const ScopedWrapperEnv              env(invoking->uid);
		const auto                          error = PrepareInvokingGuiEnvironment(nullptr);
		ok &= Expect(error.has_value() && State().sequence.empty(),
		             "null GUI probe callback fails closed before switching credentials");
	}

	// Successful probe runs under invoking credentials and restores root in exact order.
	{
		const ScopedFakeGuiProbeCredentials guard;
		const ScopedWrapperEnv              env(invoking->uid);
		const auto                          error = PrepareInvokingGuiEnvironment(RecordingProbe);
		const std::vector<std::string>      expected_sequence{
		    "initgroups_switch", "setegid_switch",  "seteuid_switch",    "probe",
		    "seteuid_restore",   "setegid_restore", "setgroups_restore",
		};
		ok &= Expect(!error.has_value(), "successful GUI probe returns no error");
		ok &= Expect(State().probe_calls == 1 && State().probe_observed_euid == invoking->uid &&
		                 State().probe_observed_egid == invoking->gid &&
		                 State().probe_observed_groups == std::vector<gid_t>{invoking->gid},
		             "GUI probe runs under invoking user effective credentials and groups");
		ok &= Expect(State().sequence == expected_sequence,
		             "GUI probe switches to user, probes, then restores root in order");
		ok &= Expect(IsRestored(State()), "GUI probe leaves root credentials restored");
	}

	// Switch and group failures return an error, prevent probing, and roll back to root.
	{
		struct SwitchCase {
			bool        fail_getgroups      = false;
			bool        fail_initgroups     = false;
			bool        fail_setegid_switch = false;
			bool        fail_seteuid_switch = false;
			bool        ignore_seteuid_user = false;
			bool        ignore_setegid_user = false;
			const char *label;
		};

		const auto cases = std::to_array<SwitchCase>({
		    {.fail_getgroups = true, .label = "getgroups failure"},
		    {.fail_initgroups = true, .label = "initgroups failure"},
		    {.fail_setegid_switch = true, .label = "setegid failure"},
		    {.fail_seteuid_switch = true, .label = "seteuid failure"},
		    {.ignore_seteuid_user = true, .label = "unverified euid after switch"},
		    {.ignore_setegid_user = true, .label = "unverified egid after switch"},
		});
		for (const auto &entry : cases) {
			FakeGuiProbeCredentials initial;
			initial.fail_getgroups      = entry.fail_getgroups;
			initial.fail_initgroups     = entry.fail_initgroups;
			initial.fail_setegid_switch = entry.fail_setegid_switch;
			initial.fail_seteuid_switch = entry.fail_seteuid_switch;
			initial.ignore_seteuid_user = entry.ignore_seteuid_user;
			initial.ignore_setegid_user = entry.ignore_setegid_user;
			const ScopedFakeGuiProbeCredentials guard(initial);
			const ScopedWrapperEnv              env(invoking->uid);
			const auto error = PrepareInvokingGuiEnvironment(RecordingProbe);
			ok &= Expect(error.has_value() &&
			                 error->contains("Failed to assume invoking credentials"),
			             std::string("GUI probe reports switch failure: ") + entry.label);
			ok &= Expect(State().probe_calls == 0,
			             std::string("failed switch prevents GUI probe: ") + entry.label);
			ok &= Expect(IsRestored(State()),
			             std::string("failed switch restores root credentials: ") + entry.label);
		}
	}

	// A throwing probe restores credentials in order before rethrowing.
	{
		const ScopedFakeGuiProbeCredentials guard;
		const ScopedWrapperEnv              env(invoking->uid);
		bool                                caught = false;
		try {
			(void)PrepareInvokingGuiEnvironment(ThrowingProbe);
		} catch (const std::runtime_error &) {
			caught = true;
		}
		const std::vector<std::string> expected_sequence{
		    "initgroups_switch", "setegid_switch",  "seteuid_switch",    "probe",
		    "seteuid_restore",   "setegid_restore", "setgroups_restore",
		};
		ok &= Expect(caught, "GUI probe exception propagates after restoration");
		ok &= Expect(State().sequence == expected_sequence && IsRestored(State()),
		             "throwing GUI probe restores root credentials in order");
	}

	// Restoration failures (after normal return or probe exception) fail closed via _exit(1).
	{
		struct RestoreCase {
			bool        fail_seteuid = false;
			bool        fail_setegid = false;
			bool        fail_groups  = false;
			bool        throw_probe  = false;
			const char *label;
		};

		const auto cases = std::to_array<RestoreCase>({
		    {.fail_seteuid = true, .label = "seteuid restore failure"},
		    {.fail_setegid = true, .label = "setegid restore failure"},
		    {.fail_groups = true, .label = "setgroups restore failure"},
		    {
		        .fail_seteuid = true,
		        .throw_probe  = true,
		        .label        = "restore failure during probe exception",
		    },
		});
		for (const auto &entry : cases) {
			const pid_t child = fork();
			if (child == 0) {
				FakeGuiProbeCredentials initial;
				initial.fail_seteuid_restore = entry.fail_seteuid;
				initial.fail_setegid_restore = entry.fail_setegid;
				initial.fail_setgroups       = entry.fail_groups;
				const ScopedFakeGuiProbeCredentials guard(initial);
				const ScopedWrapperEnv              env(invoking->uid);
				std::ostringstream const            err;
				StreamRedirect const                redirect(std::cerr, err.rdbuf());
				try {
					(void)PrepareInvokingGuiEnvironment(entry.throw_probe ? ThrowingProbe
					                                                      : RecordingProbe);
				} catch (...) {
					_exit(3);
				}
				_exit(2);
			}
			int status = 0;
			ok &= Expect(child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) &&
			                 WEXITSTATUS(status) == EXIT_FAILURE,
			             std::string("GUI probe restore failure terminates fail-closed: ") +
			                 entry.label);
		}
	}

	return ok;
}
