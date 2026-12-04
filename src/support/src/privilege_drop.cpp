#include "support/privilege_drop.hpp"

#include "support/invoking_user.hpp"
#include "syscalls/internal.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdlib>
#include <expected>
#include <utility>
#include <vector>

#include <grp.h>
#include <unistd.h>

#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/types.h>

#include <linux/capability.h>
#include <linux/prctl.h>

namespace howdy::native {

	namespace {

		template <typename Id> struct ProcessIds {
			Id real{};
			Id effective{};
			Id saved{};
		};

		template <typename Id>
		auto MatchIds(const ProcessIds<Id> &ids, Id expected) noexcept -> bool {
			return ids.real == expected && ids.effective == expected && ids.saved == expected;
		}

		constexpr auto kInvalidUid = static_cast<uid_t>(-1);
		constexpr auto kInvalidGid = static_cast<gid_t>(-1);

		auto CanDropTo(const InvokingUser &user) noexcept -> bool {
			return user.Uid() != 0 && user.Uid() != kInvalidUid && user.Gid() != kInvalidGid &&
			       !user.Name().empty() && !user.Name().contains('\0');
		}

		auto IdentityFailure(IdentityErrorKind kind) noexcept -> std::unexpected<IdentityError> {
			return std::unexpected(IdentityError{.kind = kind, .error_number = errno});
		}

		auto VerifyPermanentIds(uid_t uid, gid_t gid) noexcept -> bool {
			ProcessIds<uid_t> users;
			ProcessIds<gid_t> groups;
			if (getresuid(&users.real, &users.effective, &users.saved) != 0 ||
			    getresgid(&groups.real, &groups.effective, &groups.saved) != 0 ||
			    !MatchIds(users, uid) || !MatchIds(groups, gid) ||
			    prctl(PR_GET_NO_NEW_PRIVS, 0UL, 0UL, 0UL, 0UL) != 1) {
				return false;
			}
			__user_cap_header_struct header{.version = _LINUX_CAPABILITY_VERSION_3, .pid = 0};
			std::array<__user_cap_data_struct, _LINUX_CAPABILITY_U32S_3> capabilities{};
			if (syscall(SYS_capget, &header, capabilities.data()) != 0) {
				return false;
			}
			return std::ranges::all_of(capabilities, [](const __user_cap_data_struct &set) -> bool {
				return set.permitted == 0 && set.effective == 0;
			});
		}

	}  // namespace

	PermanentlyDroppedPrivileges::PermanentlyDroppedPrivileges(
	    PermanentlyDroppedPrivileges &&other) noexcept
	    : identity_(std::exchange(other.identity_, {.uid = kInvalidUid, .gid = kInvalidGid})) {}

	auto PermanentlyDroppedPrivileges::operator=(PermanentlyDroppedPrivileges &&other) noexcept
	    -> PermanentlyDroppedPrivileges & {
		if (this != &other) {
			identity_ = std::exchange(other.identity_, {.uid = kInvalidUid, .gid = kInvalidGid});
		}
		return *this;
	}

	auto PermanentlyDroppedPrivileges::Check() const noexcept -> bool {
		return identity_.uid != kInvalidUid && VerifyPermanentIds(identity_.uid, identity_.gid);
	}

	auto DropPrivilegesPermanently(const InvokingUser &user) noexcept
	    -> std::expected<PermanentlyDroppedPrivileges, IdentityError> {
		using enum IdentityErrorKind;
		if (!CanDropTo(user)) {
			return std::unexpected(IdentityError{.kind = kInvalidIdentity});
		}
		if (syscalls::SetNoNewPrivileges() != 0) {
			return IdentityFailure(kVerifyCredentials);
		}
		if (syscalls::Initgroups(user.Name().c_str(), user.Gid()) != 0) {
			return IdentityFailure(kSetGroups);
		}
		if (setresgid(user.Gid(), user.Gid(), user.Gid()) != 0) {
			return IdentityFailure(kSetGroup);
		}
		if (setresuid(user.Uid(), user.Uid(), user.Uid()) != 0) {
			return IdentityFailure(kSetUser);
		}
		if (!VerifyPermanentIds(user.Uid(), user.Gid())) {
			return std::unexpected(IdentityError{.kind = kVerifyCredentials});
		}
		return PermanentlyDroppedPrivileges({.uid = user.Uid(), .gid = user.Gid()});
	}

	auto ConfirmUnprivilegedProcess() noexcept
	    -> std::expected<PermanentlyDroppedPrivileges, IdentityError> {
		const auto uid = getuid();
		const auto gid = getgid();
		if (uid == 0 || uid == kInvalidUid || gid == kInvalidGid) {
			return std::unexpected(IdentityError{.kind = IdentityErrorKind::kInvalidIdentity});
		}
		if (syscalls::SetNoNewPrivileges() != 0 || !VerifyPermanentIds(uid, gid)) {
			return IdentityFailure(IdentityErrorKind::kVerifyCredentials);
		}
		return PermanentlyDroppedPrivileges({.uid = uid, .gid = gid});
	}

	ScopedEffectiveIdentity::ScopedEffectiveIdentity(gid_t              group,
	                                                 std::vector<gid_t> groups) noexcept
	    : group_(group)
	    , groups_(std::move(groups)) {}

	ScopedEffectiveIdentity::ScopedEffectiveIdentity(ScopedEffectiveIdentity &&other) noexcept
	    : group_(other.group_)
	    , groups_(std::move(other.groups_))
	    , active_(std::exchange(other.active_, false)) {}

	ScopedEffectiveIdentity::~ScopedEffectiveIdentity() {
		if (!Restore()) {
			// Continuing with partially restored process credentials crosses INV-SUP-005.
			_exit(EXIT_FAILURE);
		}
	}

	auto ScopedEffectiveIdentity::Restore() noexcept -> std::expected<void, IdentityError> {
		using enum IdentityErrorKind;
		if (!active_) {
			return {};
		}
		if (seteuid(0) != 0) {
			return IdentityFailure(kSetUser);
		}
		if (setegid(group_) != 0) {
			return IdentityFailure(kSetGroup);
		}
		if (setgroups(groups_.size(), groups_.data()) != 0) {
			return IdentityFailure(kSetGroups);
		}
		if (geteuid() != 0 || getegid() != group_) {
			return std::unexpected(IdentityError{.kind = kVerifyCredentials});
		}
		active_ = false;
		return {};
	}

	auto AssumeEffectiveIdentity(const InvokingUser &user)
	    -> std::expected<ScopedEffectiveIdentity, IdentityError> {
		using enum IdentityErrorKind;
		if (geteuid() != 0 || !CanDropTo(user)) {
			return std::unexpected(IdentityError{.kind = kInvalidIdentity});
		}
		const int size = getgroups(0, nullptr);
		if (size < 0) {
			return IdentityFailure(kReadCredentials);
		}
		std::vector<gid_t> groups(static_cast<std::size_t>(size));
		const int          read = getgroups(size, groups.data());
		if (read < 0) {
			return IdentityFailure(kReadCredentials);
		}
		if (read != size) {
			return std::unexpected(IdentityError{.kind = kReadCredentials});
		}

		ScopedEffectiveIdentity identity(getegid(), std::move(groups));
		if (syscalls::Initgroups(user.Name().c_str(), user.Gid()) != 0) {
			return IdentityFailure(kSetGroups);
		}
		if (setegid(user.Gid()) != 0) {
			return IdentityFailure(kSetGroup);
		}
		if (seteuid(user.Uid()) != 0) {
			return IdentityFailure(kSetUser);
		}
		if (geteuid() != user.Uid() || getegid() != user.Gid()) {
			return std::unexpected(IdentityError{.kind = kVerifyCredentials});
		}
		return identity;
	}

}  // namespace howdy::native
