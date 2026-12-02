#include "support/invoking_user.hpp"
#include "support/privilege_drop.hpp"
#include "support_testing/forge_capability.hpp"
#include "test_support.hpp"

#include <array>
#include <cerrno>
#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <sys/syscall.h>
#include <sys/types.h>

#include <linux/capability.h>
#include <linux/prctl.h>

namespace {

	using howdy::native::ConfirmUnprivilegedProcess;
	using howdy::native::DropPrivilegesPermanently;
	using howdy::native::IdentityErrorKind;
	using howdy::native::InvokingUser;
	using howdy::native::support_testing::InvokingUserTestAccess;
	using howdy::test::Expect;

	constexpr uid_t kUserUid = 1000;
	constexpr gid_t kUserGid = 1001;

	struct FakePermanentCredentials {
		bool                     active           = false;
		uid_t                    ruid             = 0;
		uid_t                    euid             = 0;
		uid_t                    suid             = 0;
		gid_t                    rgid             = 0;
		gid_t                    egid             = 0;
		gid_t                    sgid             = 0;
		int                      no_new_privs     = 0;
		std::uint32_t            cap_permitted_lo = 0;
		std::uint32_t            cap_permitted_hi = 0;
		std::uint32_t            cap_effective_lo = 0;
		std::uint32_t            cap_effective_hi = 0;
		std::string              fail_call;
		std::string              stale_id;
		bool                     ignore_set_nnp = false;
		std::string              initgroups_user;
		gid_t                    initgroups_gid = 0;
		std::vector<std::string> calls;
	};

	auto State() -> FakePermanentCredentials & {
		static FakePermanentCredentials state;
		return state;
	}

	class ScopedFakePermanentCredentials final {
	public:
		explicit ScopedFakePermanentCredentials(FakePermanentCredentials initial = {}) {
			initial.active = true;
			State()        = std::move(initial);
		}

		ScopedFakePermanentCredentials(const ScopedFakePermanentCredentials &) = delete;
		auto operator=(const ScopedFakePermanentCredentials &)
		    -> ScopedFakePermanentCredentials &                           = delete;
		ScopedFakePermanentCredentials(ScopedFakePermanentCredentials &&) = delete;
		auto operator=(ScopedFakePermanentCredentials &&)
		    -> ScopedFakePermanentCredentials & = delete;

		~ScopedFakePermanentCredentials() {
			State() = FakePermanentCredentials{};
		}
	};

	auto Fail(int error_number) -> int {
		errno = error_number;
		return -1;
	}

	auto TargetUser() -> InvokingUser {
		return InvokingUserTestAccess::ForgeForTest(
		    {.uid = kUserUid, .gid = kUserGid, .name = "user"});
	}

}  // namespace

// GNU ld requires these exact symbol names for syscall interposition.
// NOLINTBEGIN(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
extern "C" auto __real_getuid() -> uid_t;
extern "C" auto __wrap_getuid() -> uid_t;
extern "C" auto __real_getgid() -> gid_t;
extern "C" auto __wrap_getgid() -> gid_t;
extern "C" auto __real_getresuid(uid_t *ruid, uid_t *euid, uid_t *suid) -> int;
extern "C" auto __wrap_getresuid(uid_t *ruid, uid_t *euid, uid_t *suid) -> int;
extern "C" auto __real_getresgid(gid_t *rgid, gid_t *egid, gid_t *sgid) -> int;
extern "C" auto __wrap_getresgid(gid_t *rgid, gid_t *egid, gid_t *sgid) -> int;
extern "C" auto __real_setresgid(gid_t rgid, gid_t egid, gid_t sgid) -> int;
extern "C" auto __wrap_setresgid(gid_t rgid, gid_t egid, gid_t sgid) -> int;
extern "C" auto __real_setresuid(uid_t ruid, uid_t euid, uid_t suid) -> int;
extern "C" auto __wrap_setresuid(uid_t ruid, uid_t euid, uid_t suid) -> int;
extern "C" auto __real_initgroups(const char *user, gid_t group) -> int;
extern "C" auto __wrap_initgroups(const char *user, gid_t group) -> int;
extern "C" auto __real_prctl(int option, std::uintptr_t arg2, std::uintptr_t arg3,
                             std::uintptr_t arg4, std::uintptr_t arg5) -> int;
extern "C" auto __wrap_prctl(int option, std::uintptr_t arg2, std::uintptr_t arg3,
                             std::uintptr_t arg4, std::uintptr_t arg5) -> int;
extern "C" auto __real_syscall(std::intptr_t number, std::intptr_t arg1, void *arg2,
                               std::intptr_t arg3, std::intptr_t arg4, std::intptr_t arg5,
                               std::intptr_t arg6) -> std::intptr_t;
extern "C" auto __wrap_syscall(std::intptr_t number, std::intptr_t arg1, void *arg2,
                               std::intptr_t arg3, std::intptr_t arg4, std::intptr_t arg5,
                               std::intptr_t arg6) -> std::intptr_t;

extern "C" auto __wrap_getuid() -> uid_t {
	const auto &state = State();
	if (!state.active) {
		return __real_getuid();
	}
	return state.ruid;
}

extern "C" auto __wrap_getgid() -> gid_t {
	const auto &state = State();
	if (!state.active) {
		return __real_getgid();
	}
	return state.rgid;
}

extern "C" auto __wrap_getresuid(uid_t *ruid, uid_t *euid, uid_t *suid) -> int {
	auto &state = State();
	if (!state.active) {
		return __real_getresuid(ruid, euid, suid);
	}
	state.calls.emplace_back("getresuid");
	if (state.fail_call == "getresuid") {
		return Fail(EIO);
	}
	*ruid = state.ruid;
	*euid = state.euid;
	*suid = state.suid;
	return 0;
}

extern "C" auto __wrap_getresgid(gid_t *rgid, gid_t *egid, gid_t *sgid) -> int {
	auto &state = State();
	if (!state.active) {
		return __real_getresgid(rgid, egid, sgid);
	}
	state.calls.emplace_back("getresgid");
	if (state.fail_call == "getresgid") {
		return Fail(EIO);
	}
	*rgid = state.rgid;
	*egid = state.egid;
	*sgid = state.sgid;
	return 0;
}

extern "C" auto __wrap_initgroups(const char *user, gid_t group) -> int {
	auto &state = State();
	if (!state.active) {
		return __real_initgroups(user, group);
	}
	state.calls.emplace_back("initgroups");
	state.initgroups_user = user;
	state.initgroups_gid  = group;
	if (state.euid != 0) {
		return Fail(EPERM);
	}
	if (state.fail_call == "initgroups") {
		return Fail(EIO);
	}
	return 0;
}

extern "C" auto __wrap_setresgid(gid_t rgid, gid_t egid, gid_t sgid) -> int {
	auto &state = State();
	if (!state.active) {
		return __real_setresgid(rgid, egid, sgid);
	}
	state.calls.emplace_back("setresgid");
	if (state.euid != 0) {
		return Fail(EPERM);
	}
	if (state.fail_call == "setresgid") {
		return Fail(EIO);
	}
	if (state.stale_id != "rgid") {
		state.rgid = rgid;
	}
	if (state.stale_id != "egid") {
		state.egid = egid;
	}
	if (state.stale_id != "sgid") {
		state.sgid = sgid;
	}
	return 0;
}

extern "C" auto __wrap_setresuid(uid_t ruid, uid_t euid, uid_t suid) -> int {
	auto &state = State();
	if (!state.active) {
		return __real_setresuid(ruid, euid, suid);
	}
	state.calls.emplace_back("setresuid");
	if (state.euid != 0) {
		return Fail(EPERM);
	}
	if (state.fail_call == "setresuid") {
		return Fail(EIO);
	}
	if (state.stale_id != "ruid") {
		state.ruid = ruid;
	}
	if (state.stale_id != "euid") {
		state.euid = euid;
	}
	if (state.stale_id != "suid") {
		state.suid = suid;
	}
	return 0;
}

extern "C" auto __wrap_prctl(int option, std::uintptr_t arg2, std::uintptr_t arg3,
                             std::uintptr_t arg4, std::uintptr_t arg5) -> int {
	auto &state = State();
	if (!state.active) {
		return __real_prctl(option, arg2, arg3, arg4, arg5);
	}
	if (option == PR_SET_NO_NEW_PRIVS) {
		state.calls.emplace_back("prctl_set_nnp");
		if (state.fail_call == "prctl_set_nnp") {
			return Fail(EINVAL);
		}
		if (!state.ignore_set_nnp) {
			state.no_new_privs = 1;
		}
		return 0;
	}
	if (option == PR_GET_NO_NEW_PRIVS) {
		state.calls.emplace_back("prctl_get_nnp");
		if (state.fail_call == "prctl_get_nnp") {
			return Fail(EINVAL);
		}
		return state.no_new_privs;
	}
	return __real_prctl(option, arg2, arg3, arg4, arg5);
}

extern "C" auto __wrap_syscall(std::intptr_t number, std::intptr_t arg1, void *arg2,
                               std::intptr_t arg3, std::intptr_t arg4, std::intptr_t arg5,
                               std::intptr_t arg6) -> std::intptr_t {
	auto &state = State();
	if (!state.active) {
		return __real_syscall(number, arg1, arg2, arg3, arg4, arg5, arg6);
	}
	if (number == SYS_capget) {
		state.calls.emplace_back("capget");
		if (state.fail_call == "capget") {
			return Fail(EFAULT);
		}
		const std::span<__user_cap_data_struct, _LINUX_CAPABILITY_U32S_3> caps(
		    static_cast<__user_cap_data_struct *>(arg2), _LINUX_CAPABILITY_U32S_3);
		caps.front().permitted = state.cap_permitted_lo;
		caps.front().effective = state.cap_effective_lo;
		caps.back().permitted  = state.cap_permitted_hi;
		caps.back().effective  = state.cap_effective_hi;
		return 0;
	}
	return __real_syscall(number, arg1, arg2, arg3, arg4, arg5, arg6);
}

// NOLINTEND(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)

namespace {

	auto DropFollowsOrderingAndVerifiesProof() -> bool {
		const ScopedFakePermanentCredentials guard;
		auto                                 proof = DropPrivilegesPermanently(TargetUser());
		bool                           ok = Expect(proof.has_value(), "permanent drop succeeds");
		const std::vector<std::string> expected_calls{
		    "prctl_set_nnp", "initgroups", "setresgid",     "setresuid",
		    "getresuid",     "getresgid",  "prctl_get_nnp", "capget",
		};
		ok &= Expect(State().calls == expected_calls,
		             "permanent drop executes in fail-closed order and verifies all invariants");
		ok &= Expect(State().initgroups_user == "user" && State().initgroups_gid == kUserGid,
		             "initgroups receives target username and gid");
		ok &= Expect(State().ruid == kUserUid && State().euid == kUserUid &&
		                 State().suid == kUserUid && State().rgid == kUserGid &&
		                 State().egid == kUserGid && State().sgid == kUserGid,
		             "all real, effective, and saved IDs switch to target user");
		if (proof) {
			ok &= Expect(proof->Check(), "proof Check() succeeds with verified credentials");
			const auto moved = std::move(*proof);
			ok &= Expect(moved.Check() && !proof->Check(),
			             "moving permanent proof revokes moved-from source");
		}
		return ok;
	}

	auto StepFailuresStopDropFailClosed() -> bool {
		struct StepCase {
			std::string              fail_call;
			IdentityErrorKind        expected_kind;
			int                      expected_errno;
			std::vector<std::string> expected_calls;
			const char              *label;
		};

		const auto cases = std::to_array<StepCase>({
		    {
		        .fail_call      = "prctl_set_nnp",
		        .expected_kind  = IdentityErrorKind::kVerifyCredentials,
		        .expected_errno = EINVAL,
		        .expected_calls = {"prctl_set_nnp"},
		        .label          = "PR_SET_NO_NEW_PRIVS failure",
		    },
		    {
		        .fail_call      = "initgroups",
		        .expected_kind  = IdentityErrorKind::kSetGroups,
		        .expected_errno = EIO,
		        .expected_calls = {"prctl_set_nnp", "initgroups"},
		        .label          = "initgroups failure",
		    },
		    {
		        .fail_call      = "setresgid",
		        .expected_kind  = IdentityErrorKind::kSetGroup,
		        .expected_errno = EIO,
		        .expected_calls = {"prctl_set_nnp", "initgroups", "setresgid"},
		        .label          = "setresgid failure",
		    },
		    {
		        .fail_call      = "setresuid",
		        .expected_kind  = IdentityErrorKind::kSetUser,
		        .expected_errno = EIO,
		        .expected_calls = {"prctl_set_nnp", "initgroups", "setresgid", "setresuid"},
		        .label          = "setresuid failure",
		    },
		});

		bool ok = true;
		for (const auto &entry : cases) {
			FakePermanentCredentials initial;
			initial.fail_call = entry.fail_call;
			const ScopedFakePermanentCredentials guard(initial);
			const auto                           result = DropPrivilegesPermanently(TargetUser());
			ok &= Expect(!result && result.error().kind == entry.expected_kind &&
			                 result.error().error_number == entry.expected_errno,
			             std::string("step failure reports expected error: ") + entry.label);
			ok &= Expect(State().calls == entry.expected_calls,
			             std::string("step failure stops later transitions: ") + entry.label);
		}

		// Non-root caller fails at initgroups with EPERM and never calls setresgid/setresuid.
		FakePermanentCredentials non_root;
		non_root.ruid = kUserUid;
		non_root.euid = kUserUid;
		non_root.suid = kUserUid;
		const ScopedFakePermanentCredentials guard(non_root);
		const auto                           result = DropPrivilegesPermanently(TargetUser());
		ok &= Expect(!result && result.error().kind == IdentityErrorKind::kSetGroups &&
		                 result.error().error_number == EPERM &&
		                 State().calls == std::vector<std::string>{"prctl_set_nnp", "initgroups"},
		             "non-root drop fails at initgroups without invoking setresgid or setresuid");
		return ok;
	}

	auto VerificationMismatchesFailDrop() -> bool {
		struct VerifyCase {
			std::string   fail_call;
			std::string   stale_id;
			bool          ignore_set_nnp   = false;
			std::uint32_t cap_permitted_lo = 0;
			std::uint32_t cap_permitted_hi = 0;
			std::uint32_t cap_effective_lo = 0;
			std::uint32_t cap_effective_hi = 0;
			const char   *label;
		};

		const auto cases = std::to_array<VerifyCase>({
		    {.fail_call = "getresuid", .label = "getresuid error"},
		    {.fail_call = "getresgid", .label = "getresgid error"},
		    {.stale_id = "ruid", .label = "stale real uid"},
		    {.stale_id = "euid", .label = "stale effective uid"},
		    {.stale_id = "suid", .label = "stale saved uid"},
		    {.stale_id = "rgid", .label = "stale real gid"},
		    {.stale_id = "egid", .label = "stale effective gid"},
		    {.stale_id = "sgid", .label = "stale saved gid"},
		    {.ignore_set_nnp = true, .label = "PR_GET_NO_NEW_PRIVS returns 0"},
		    {.fail_call = "prctl_get_nnp", .label = "PR_GET_NO_NEW_PRIVS error"},
		    {.fail_call = "capget", .label = "capget error"},
		    {.cap_permitted_lo = 1U, .label = "retained permitted capability (low word)"},
		    {.cap_permitted_hi = 1U, .label = "retained permitted capability (high word)"},
		    {.cap_effective_lo = 1U, .label = "retained effective capability (low word)"},
		    {.cap_effective_hi = 1U, .label = "retained effective capability (high word)"},
		});

		bool ok = true;
		for (const auto &entry : cases) {
			FakePermanentCredentials initial;
			initial.fail_call        = entry.fail_call;
			initial.stale_id         = entry.stale_id;
			initial.ignore_set_nnp   = entry.ignore_set_nnp;
			initial.cap_permitted_lo = entry.cap_permitted_lo;
			initial.cap_permitted_hi = entry.cap_permitted_hi;
			initial.cap_effective_lo = entry.cap_effective_lo;
			initial.cap_effective_hi = entry.cap_effective_hi;
			const ScopedFakePermanentCredentials guard(initial);
			const auto                           result = DropPrivilegesPermanently(TargetUser());
			ok &= Expect(!result && result.error().kind == IdentityErrorKind::kVerifyCredentials,
			             std::string("verification mismatch fails closed: ") + entry.label);
		}
		return ok;
	}

	auto ConfirmUnprivilegedChecksAllInvariants() -> bool {
		constexpr auto invalid_uid = static_cast<uid_t>(-1);
		constexpr auto invalid_gid = static_cast<gid_t>(-1);

		const auto clean_state = [] -> FakePermanentCredentials {
			FakePermanentCredentials state;
			state.ruid = kUserUid;
			state.euid = kUserUid;
			state.suid = kUserUid;
			state.rgid = kUserGid;
			state.egid = kUserGid;
			state.sgid = kUserGid;
			return state;
		};

		bool ok = true;
		{
			const ScopedFakePermanentCredentials guard(clean_state());
			const auto                           confirmed = ConfirmUnprivilegedProcess();
			const std::vector<std::string>       expected_calls{
			    "prctl_set_nnp", "getresuid", "getresgid", "prctl_get_nnp", "capget",
			};
			ok &= Expect(confirmed.has_value() && confirmed->Check(),
			             "ConfirmUnprivilegedProcess succeeds for clean non-root process");
			ok &= Expect(State().calls.size() >= expected_calls.size() &&
			                 std::vector<std::string>(State().calls.begin(),
			                                          State().calls.begin() + 5) == expected_calls,
			             "ConfirmUnprivilegedProcess verifies no-new-privs, IDs, and capabilities");
		}

		struct InvalidIdCase {
			uid_t       ruid;
			gid_t       rgid;
			const char *label;
		};

		const auto invalid_id_cases = std::to_array<InvalidIdCase>({
		    {.ruid = 0, .rgid = kUserGid, .label = "root real uid"},
		    {.ruid = invalid_uid, .rgid = kUserGid, .label = "invalid real uid"},
		    {.ruid = kUserUid, .rgid = invalid_gid, .label = "invalid real gid"},
		});

		for (const auto &entry : invalid_id_cases) {
			auto initial = clean_state();
			initial.ruid = entry.ruid;
			initial.euid = entry.ruid;
			initial.suid = entry.ruid;
			initial.rgid = entry.rgid;
			initial.egid = entry.rgid;
			initial.sgid = entry.rgid;
			const ScopedFakePermanentCredentials guard(initial);
			const auto                           denied = ConfirmUnprivilegedProcess();
			ok &= Expect(!denied && denied.error().kind == IdentityErrorKind::kInvalidIdentity &&
			                 State().calls.empty(),
			             std::string("ConfirmUnprivilegedProcess rejects ") + entry.label);
		}

		struct ConfirmFailureCase {
			uid_t         euid = kUserUid;
			uid_t         suid = kUserUid;
			gid_t         egid = kUserGid;
			gid_t         sgid = kUserGid;
			std::string   fail_call;
			bool          ignore_set_nnp   = false;
			std::uint32_t cap_permitted_lo = 0;
			std::uint32_t cap_permitted_hi = 0;
			std::uint32_t cap_effective_lo = 0;
			std::uint32_t cap_effective_hi = 0;
			const char   *label;
		};

		const auto failure_cases = std::to_array<ConfirmFailureCase>({
		    {.fail_call = "prctl_set_nnp", .label = "PR_SET_NO_NEW_PRIVS error"},
		    {.fail_call = "getresuid", .label = "getresuid error"},
		    {.fail_call = "getresgid", .label = "getresgid error"},
		    {.euid = 0, .label = "retained root effective uid"},
		    {.suid = 0, .label = "retained root saved uid"},
		    {.euid = kUserUid + 1, .label = "mismatched effective uid"},
		    {.egid = 0, .label = "retained root effective gid"},
		    {.sgid = 0, .label = "retained root saved gid"},
		    {.egid = kUserGid + 1, .label = "mismatched effective gid"},
		    {.ignore_set_nnp = true, .label = "PR_GET_NO_NEW_PRIVS returns 0"},
		    {.fail_call = "prctl_get_nnp", .label = "PR_GET_NO_NEW_PRIVS error"},
		    {.fail_call = "capget", .label = "capget error"},
		    {.cap_permitted_lo = 1U, .label = "retained permitted capability (low word)"},
		    {.cap_permitted_hi = 1U, .label = "retained permitted capability (high word)"},
		    {.cap_effective_lo = 1U, .label = "retained effective capability (low word)"},
		    {.cap_effective_hi = 1U, .label = "retained effective capability (high word)"},
		});

		for (const auto &entry : failure_cases) {
			auto initial             = clean_state();
			initial.euid             = entry.euid;
			initial.suid             = entry.suid;
			initial.egid             = entry.egid;
			initial.sgid             = entry.sgid;
			initial.fail_call        = entry.fail_call;
			initial.ignore_set_nnp   = entry.ignore_set_nnp;
			initial.cap_permitted_lo = entry.cap_permitted_lo;
			initial.cap_permitted_hi = entry.cap_permitted_hi;
			initial.cap_effective_lo = entry.cap_effective_lo;
			initial.cap_effective_hi = entry.cap_effective_hi;
			const ScopedFakePermanentCredentials guard(initial);
			const auto                           denied = ConfirmUnprivilegedProcess();
			ok &= Expect(!denied && denied.error().kind == IdentityErrorKind::kVerifyCredentials,
			             std::string("ConfirmUnprivilegedProcess fails closed on ") + entry.label);
		}
		return ok;
	}

}  // namespace

auto main() -> int {
	bool ok = true;
	ok &= DropFollowsOrderingAndVerifiesProof();
	ok &= StepFailuresStopDropFailClosed();
	ok &= VerificationMismatchesFailDrop();
	ok &= ConfirmUnprivilegedChecksAllInvariants();
	return ok ? 0 : 1;
}
