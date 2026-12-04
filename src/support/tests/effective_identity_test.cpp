#include "support/invoking_user.hpp"
#include "support/privilege_drop.hpp"
#include "support_testing/forge_capability.hpp"
#include "test_support.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdlib>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <stdlib.h>
#include <unistd.h>

#include <sys/types.h>
#include <sys/wait.h>

namespace {

	using howdy::native::AssumeEffectiveIdentity;
	using howdy::native::IdentityErrorKind;
	using howdy::native::InvokingUser;
	using howdy::native::support_testing::InvokingUserTestAccess;
	using howdy::test::Expect;

	constexpr uid_t kUserUid = 1000;
	constexpr gid_t kUserGid = 1001;
	constexpr gid_t kRootGid = 42;

	auto RootGroups() -> std::vector<gid_t> {
		return {0, 7};
	}

	// Emulates kernel effective-ID transitions for non-root unit tests. Only active while a
	// ScopedFakeCredentials guard is alive on the current test.
	struct FakeCredentials {
		bool               active               = false;
		uid_t              euid                 = 0;
		gid_t              egid                 = kRootGid;
		std::vector<gid_t> groups               = RootGroups();
		int                group_count_override = -1;
		int                group_read_errno     = 0;
		bool               fail_getgroups       = false;
		bool               fail_initgroups      = false;
		bool               fail_setegid_switch  = false;
		bool               fail_seteuid_switch  = false;
		bool               fail_seteuid_restore = false;
		bool               fail_setegid_restore = false;
		bool               fail_setgroups       = false;
		bool               ignore_seteuid_user  = false;
		bool               ignore_setegid_user  = false;
		bool               ignore_seteuid_root  = false;
		bool               ignore_setegid_root  = false;
		std::size_t        syscall_count        = 0;
	};

	auto State() -> FakeCredentials & {
		static FakeCredentials state;
		return state;
	}

	class ScopedFakeCredentials final {
	public:
		explicit ScopedFakeCredentials(FakeCredentials initial = {}) {
			initial.active = true;
			State()        = std::move(initial);
		}

		ScopedFakeCredentials(const ScopedFakeCredentials &)                     = delete;
		auto operator=(const ScopedFakeCredentials &) -> ScopedFakeCredentials & = delete;
		ScopedFakeCredentials(ScopedFakeCredentials &&)                          = delete;
		auto operator=(ScopedFakeCredentials &&) -> ScopedFakeCredentials &      = delete;

		~ScopedFakeCredentials() {
			State() = FakeCredentials{};
		}
	};

	auto Fail(int error_number) -> int {
		errno = error_number;
		return -1;
	}

	auto IsRestored(const FakeCredentials &state, gid_t expected_egid,
	                const std::vector<gid_t> &expected_groups) -> bool {
		return state.euid == 0 && state.egid == expected_egid && state.groups == expected_groups;
	}

	auto TargetUser() -> InvokingUser {
		return InvokingUserTestAccess::ForgeForTest(
		    {.uid = kUserUid, .gid = kUserGid, .name = "user"});
	}

	auto RunGetgroups(int size, gid_t *list) -> int {
		auto &state = State();
		++state.syscall_count;
		if (state.fail_getgroups) {
			return Fail(EIO);
		}
		if (size == 0) {
			return state.group_count_override >= 0 ? state.group_count_override
			                                       : static_cast<int>(state.groups.size());
		}
		if (state.group_read_errno != 0) {
			return Fail(state.group_read_errno);
		}
		if (static_cast<std::size_t>(size) < state.groups.size()) {
			return Fail(EINVAL);
		}
		std::ranges::copy(state.groups, std::span(list, static_cast<std::size_t>(size)).begin());
		return static_cast<int>(state.groups.size());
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
	auto &state = State();
	if (!state.active) {
		return __real_geteuid();
	}
	++state.syscall_count;
	return state.euid;
}

extern "C" auto __wrap_getegid() -> gid_t {
	auto &state = State();
	if (!state.active) {
		return __real_getegid();
	}
	++state.syscall_count;
	return state.egid;
}

extern "C" auto __wrap_getgroups(int size, gid_t *list) -> int {
	if (!State().active) {
		return __real_getgroups(size, list);
	}
	return RunGetgroups(size, list);
}

extern "C" auto __wrap___getgroups_chk(int size, gid_t *list, size_t /*listlen*/) -> int {
	return __wrap_getgroups(size, list);
}

extern "C" auto __wrap_setgroups(size_t size, const gid_t *list) -> int {
	auto &state = State();
	if (!state.active) {
		return __real_setgroups(size, list);
	}
	++state.syscall_count;
	if (state.euid != 0 && !state.ignore_seteuid_root) {
		return Fail(EPERM);
	}
	if (state.fail_setgroups) {
		return Fail(EIO);
	}
	if (size == 0) {
		state.groups.clear();
		return 0;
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
	++state.syscall_count;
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
	++state.syscall_count;
	if (state.euid != 0 && !state.ignore_seteuid_root) {
		return Fail(EPERM);
	}
	const bool restoring = gid == kRootGid;
	if ((restoring && state.fail_setegid_restore) || (!restoring && state.fail_setegid_switch)) {
		return Fail(EIO);
	}
	if ((restoring && !state.ignore_setegid_root) || (!restoring && !state.ignore_setegid_user)) {
		state.egid = gid;
	}
	return 0;
}

extern "C" auto __wrap_seteuid(uid_t uid) -> int {
	auto &state = State();
	if (!state.active) {
		return __real_seteuid(uid);
	}
	++state.syscall_count;
	const bool restoring = uid == 0;
	if ((restoring && state.fail_seteuid_restore) || (!restoring && state.fail_seteuid_switch)) {
		return Fail(EIO);
	}
	if ((restoring && !state.ignore_seteuid_root) || (!restoring && !state.ignore_seteuid_user)) {
		state.euid = uid;
	}
	return 0;
}

// NOLINTEND(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)

namespace {

	auto AssumesAndRestoresCredentials() -> bool {
		bool ok = true;
		for (const bool no_groups : {false, true}) {
			FakeCredentials initial;
			if (no_groups) {
				initial.groups.clear();
			}
			const auto                  expected_groups = initial.groups;
			const ScopedFakeCredentials guard(initial);

			auto assumed = AssumeEffectiveIdentity(TargetUser());
			ok &= Expect(assumed.has_value(), "AssumeEffectiveIdentity succeeds");
			if (!assumed) {
				continue;
			}
			ok &= Expect(State().euid == kUserUid && State().egid == kUserGid &&
			                 State().groups == std::vector<gid_t>{kUserGid},
			             "effective credentials switch to invoking user");

			auto              moved       = std::move(*assumed);
			const std::size_t before_noop = State().syscall_count;
			ok &= Expect(assumed->Restore().has_value(), "moved-from Restore succeeds as no-op");
			ok &= Expect(State().syscall_count == before_noop,
			             "moved-from Restore issues no syscalls");

			ok &= Expect(moved.Restore().has_value(), "explicit Restore succeeds");
			ok &= Expect(IsRestored(State(), kRootGid, expected_groups),
			             "explicit Restore restores root credentials and saved egid/groups");

			const std::size_t after_restore = State().syscall_count;
			ok &= Expect(moved.Restore().has_value() && State().syscall_count == after_restore,
			             "repeated Restore is an idempotent no-op");
		}

		// Destructor restores credentials automatically when Restore() is not called explicitly.
		const ScopedFakeCredentials guard;
		{
			const auto assumed = AssumeEffectiveIdentity(TargetUser());
			ok &= Expect(assumed.has_value() && State().euid == kUserUid,
			             "RAII scope assumes invoking user credentials");
		}
		ok &= Expect(IsRestored(State(), kRootGid, RootGroups()),
		             "destructor restores root credentials on scope exit");
		return ok;
	}

	auto RejectsInvalidCallersAndIdentities() -> bool {
		struct InvalidCase {
			uid_t       caller_euid;
			uid_t       uid;
			gid_t       gid;
			std::string name;
			const char *label;
		};

		const auto cases = std::to_array<InvalidCase>({
		    {
		        .caller_euid = kUserUid,
		        .uid         = kUserUid,
		        .gid         = kUserGid,
		        .name        = "user",
		        .label       = "non-root caller",
		    },
		    {.caller_euid = 0, .uid = 0, .gid = kUserGid, .name = "root", .label = "root uid"},
		    {
		        .caller_euid = 0,
		        .uid         = static_cast<uid_t>(-1),
		        .gid         = kUserGid,
		        .name        = "user",
		        .label       = "invalid uid",
		    },
		    {
		        .caller_euid = 0,
		        .uid         = kUserUid,
		        .gid         = static_cast<gid_t>(-1),
		        .name        = "user",
		        .label       = "invalid gid",
		    },
		    {.caller_euid = 0, .uid = kUserUid, .gid = kUserGid, .name = "", .label = "empty name"},
		    {
		        .caller_euid = 0,
		        .uid         = kUserUid,
		        .gid         = kUserGid,
		        .name        = std::string("us\0er", 5),
		        .label       = "embedded NUL name",
		    },
		});

		bool ok = true;
		for (const auto &entry : cases) {
			FakeCredentials initial;
			initial.euid = entry.caller_euid;
			const ScopedFakeCredentials guard(initial);
			const auto                  user = InvokingUserTestAccess::ForgeForTest(
			    {.uid = entry.uid, .gid = entry.gid, .name = entry.name});
			const auto result = AssumeEffectiveIdentity(user);
			ok &= Expect(!result && result.error().kind == IdentityErrorKind::kInvalidIdentity,
			             std::string("AssumeEffectiveIdentity rejects ") + entry.label);
			ok &= Expect(State().euid == entry.caller_euid && State().egid == kRootGid &&
			                 State().groups == RootGroups(),
			             std::string("rejected ") + entry.label + " leaves credentials unchanged");
		}
		return ok;
	}

	auto GroupReadFailuresFailClosed() -> bool {
		struct GroupReadCase {
			bool        fail_query;
			int         count_override;
			int         read_errno;
			int         expected_errno;
			const char *label;
		};

		const auto cases = std::to_array<GroupReadCase>({
		    {
		        .fail_query     = true,
		        .count_override = -1,
		        .read_errno     = 0,
		        .expected_errno = EIO,
		        .label          = "size query EIO",
		    },
		    {
		        .fail_query     = false,
		        .count_override = 1,
		        .read_errno     = 0,
		        .expected_errno = EINVAL,
		        .label          = "group list grew",
		    },
		    {
		        .fail_query     = false,
		        .count_override = 3,
		        .read_errno     = 0,
		        .expected_errno = 0,
		        .label          = "group list shrank",
		    },
		    {
		        .fail_query     = false,
		        .count_override = -1,
		        .read_errno     = EPERM,
		        .expected_errno = EPERM,
		        .label          = "read EPERM",
		    },
		});

		bool ok = true;
		for (const auto &entry : cases) {
			FakeCredentials initial;
			initial.fail_getgroups       = entry.fail_query;
			initial.group_count_override = entry.count_override;
			initial.group_read_errno     = entry.read_errno;
			const ScopedFakeCredentials guard(initial);
			const auto                  result = AssumeEffectiveIdentity(TargetUser());
			ok &= Expect(!result && result.error().kind == IdentityErrorKind::kReadCredentials &&
			                 result.error().error_number == entry.expected_errno,
			             std::string("getgroups failure fails closed: ") + entry.label);
			ok &= Expect(IsRestored(State(), kRootGid, RootGroups()),
			             std::string("getgroups failure keeps root credentials: ") + entry.label);
		}
		return ok;
	}

	auto SwitchFailuresRollBackToRoot() -> bool {
		struct SwitchFailureCase {
			bool              fail_initgroups;
			bool              fail_setegid;
			bool              fail_seteuid;
			bool              ignore_seteuid;
			bool              ignore_setegid;
			IdentityErrorKind expected_kind;
			int               expected_errno;
			const char       *label;
		};

		const auto cases = std::to_array<SwitchFailureCase>({
		    {
		        .fail_initgroups = true,
		        .fail_setegid    = false,
		        .fail_seteuid    = false,
		        .ignore_seteuid  = false,
		        .ignore_setegid  = false,
		        .expected_kind   = IdentityErrorKind::kSetGroups,
		        .expected_errno  = EIO,
		        .label           = "initgroups failure",
		    },
		    {
		        .fail_initgroups = false,
		        .fail_setegid    = true,
		        .fail_seteuid    = false,
		        .ignore_seteuid  = false,
		        .ignore_setegid  = false,
		        .expected_kind   = IdentityErrorKind::kSetGroup,
		        .expected_errno  = EIO,
		        .label           = "setegid failure",
		    },
		    {
		        .fail_initgroups = false,
		        .fail_setegid    = false,
		        .fail_seteuid    = true,
		        .ignore_seteuid  = false,
		        .ignore_setegid  = false,
		        .expected_kind   = IdentityErrorKind::kSetUser,
		        .expected_errno  = EIO,
		        .label           = "seteuid failure",
		    },
		    {
		        .fail_initgroups = false,
		        .fail_setegid    = false,
		        .fail_seteuid    = false,
		        .ignore_seteuid  = true,
		        .ignore_setegid  = false,
		        .expected_kind   = IdentityErrorKind::kVerifyCredentials,
		        .expected_errno  = 0,
		        .label           = "unverified euid after switch",
		    },
		    {
		        .fail_initgroups = false,
		        .fail_setegid    = false,
		        .fail_seteuid    = false,
		        .ignore_seteuid  = false,
		        .ignore_setegid  = true,
		        .expected_kind   = IdentityErrorKind::kVerifyCredentials,
		        .expected_errno  = 0,
		        .label           = "unverified egid after switch",
		    },
		});

		bool ok = true;
		for (const auto &entry : cases) {
			FakeCredentials initial;
			initial.fail_initgroups     = entry.fail_initgroups;
			initial.fail_setegid_switch = entry.fail_setegid;
			initial.fail_seteuid_switch = entry.fail_seteuid;
			initial.ignore_seteuid_user = entry.ignore_seteuid;
			initial.ignore_setegid_user = entry.ignore_setegid;
			const ScopedFakeCredentials guard(initial);
			const auto                  result = AssumeEffectiveIdentity(TargetUser());
			ok &= Expect(!result && result.error().kind == entry.expected_kind &&
			                 result.error().error_number == entry.expected_errno,
			             std::string("switch failure reports expected error: ") + entry.label);
			ok &= Expect(IsRestored(State(), kRootGid, RootGroups()),
			             std::string("switch failure rolls back to root: ") + entry.label);
		}
		return ok;
	}

	auto RestoreFailuresTriggerFailClosedExit() -> bool {
		struct RestoreFailureCase {
			bool              fail_seteuid;
			bool              fail_setegid;
			bool              fail_setgroups;
			bool              ignore_seteuid;
			bool              ignore_setegid;
			IdentityErrorKind expected_kind;
			int               expected_errno;
			const char       *label;
		};

		const auto cases = std::to_array<RestoreFailureCase>({
		    {
		        .fail_seteuid   = true,
		        .fail_setegid   = false,
		        .fail_setgroups = false,
		        .ignore_seteuid = false,
		        .ignore_setegid = false,
		        .expected_kind  = IdentityErrorKind::kSetUser,
		        .expected_errno = EIO,
		        .label          = "seteuid(0) failure",
		    },
		    {
		        .fail_seteuid   = false,
		        .fail_setegid   = true,
		        .fail_setgroups = false,
		        .ignore_seteuid = false,
		        .ignore_setegid = false,
		        .expected_kind  = IdentityErrorKind::kSetGroup,
		        .expected_errno = EIO,
		        .label          = "setegid(group) failure",
		    },
		    {
		        .fail_seteuid   = false,
		        .fail_setegid   = false,
		        .fail_setgroups = true,
		        .ignore_seteuid = false,
		        .ignore_setegid = false,
		        .expected_kind  = IdentityErrorKind::kSetGroups,
		        .expected_errno = EIO,
		        .label          = "setgroups failure",
		    },
		    {
		        .fail_seteuid   = false,
		        .fail_setegid   = false,
		        .fail_setgroups = false,
		        .ignore_seteuid = true,
		        .ignore_setegid = false,
		        .expected_kind  = IdentityErrorKind::kVerifyCredentials,
		        .expected_errno = 0,
		        .label          = "unverified euid after restore",
		    },
		    {
		        .fail_seteuid   = false,
		        .fail_setegid   = false,
		        .fail_setgroups = false,
		        .ignore_seteuid = false,
		        .ignore_setegid = true,
		        .expected_kind  = IdentityErrorKind::kVerifyCredentials,
		        .expected_errno = 0,
		        .label          = "unverified egid after restore",
		    },
		});

		bool ok = true;
		for (const auto &entry : cases) {
			const pid_t child = fork();
			if (child == 0) {
				FakeCredentials initial;
				initial.fail_seteuid_restore = entry.fail_seteuid;
				initial.fail_setegid_restore = entry.fail_setegid;
				initial.fail_setgroups       = entry.fail_setgroups;
				initial.ignore_seteuid_root  = entry.ignore_seteuid;
				initial.ignore_setegid_root  = entry.ignore_setegid;
				const ScopedFakeCredentials guard(initial);
				{
					auto assumed = AssumeEffectiveIdentity(TargetUser());
					if (!assumed) {
						_exit(2);
					}
					const auto restored = assumed->Restore();
					if (restored || restored.error().kind != entry.expected_kind ||
					    restored.error().error_number != entry.expected_errno) {
						_exit(3);
					}
					// Leaving this scope must invoke ~ScopedEffectiveIdentity() -> _exit(1).
				}
				_exit(4);
			}
			if (!Expect(child > 0, std::string("fork succeeded for ") + entry.label)) {
				ok = false;
				continue;
			}
			int status = 0;
			ok &= Expect(waitpid(child, &status, 0) == child,
			             std::string("waitpid succeeded for ") + entry.label);
			ok &= Expect(WIFEXITED(status) && WEXITSTATUS(status) == EXIT_FAILURE,
			             std::string("failed restore terminates fail-closed (INV-SUP-005): ") +
			                 entry.label);
		}
		return ok;
	}

}  // namespace

auto main() -> int {
	bool ok = true;
	ok &= AssumesAndRestoresCredentials();
	ok &= RejectsInvalidCallersAndIdentities();
	ok &= GroupReadFailuresFailClosed();
	ok &= SwitchFailuresRollBackToRoot();
	ok &= RestoreFailuresTriggerFailClosedExit();
	return ok ? 0 : 1;
}
