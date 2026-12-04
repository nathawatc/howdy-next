#pragma once

#include "support/invoking_user.hpp"

#include <cstdint>
#include <expected>
#include <vector>

#include <sys/types.h>

namespace howdy::native {

	enum class IdentityErrorKind : std::uint8_t {
		kInvalidIdentity,
		kReadCredentials,
		kSetGroups,
		kSetGroup,
		kSetUser,
		kVerifyCredentials,
	};

	struct IdentityError {
		IdentityErrorKind kind         = IdentityErrorKind::kInvalidIdentity;
		int               error_number = 0;
	};

	class PermanentlyDroppedPrivileges;

	// Intended for a single-threaded process that exits on error, including fork-before-exec.
	[[nodiscard]] auto DropPrivilegesPermanently(const InvokingUser &user) noexcept
	    -> std::expected<PermanentlyDroppedPrivileges, IdentityError>;

	// A process that started unelevated still needs no_new_privs before executing an editor.
	[[nodiscard]] auto ConfirmUnprivilegedProcess() noexcept
	    -> std::expected<PermanentlyDroppedPrivileges, IdentityError>;

	class PermanentlyDroppedPrivileges final {
	public:
		~PermanentlyDroppedPrivileges() = default;
		PermanentlyDroppedPrivileges(PermanentlyDroppedPrivileges &&other) noexcept;
		auto operator=(PermanentlyDroppedPrivileges &&other) noexcept
		    -> PermanentlyDroppedPrivileges &;

		PermanentlyDroppedPrivileges(const PermanentlyDroppedPrivileges &) = delete;
		auto operator=(const PermanentlyDroppedPrivileges &)
		    -> PermanentlyDroppedPrivileges & = delete;

		[[nodiscard]] auto Check() const noexcept -> bool;

	private:
		friend auto DropPrivilegesPermanently(const InvokingUser &user) noexcept
		    -> std::expected<PermanentlyDroppedPrivileges, IdentityError>;

		friend auto ConfirmUnprivilegedProcess() noexcept
		    -> std::expected<PermanentlyDroppedPrivileges, IdentityError>;

		struct Identity {
			uid_t uid;
			gid_t gid;
		};

		explicit PermanentlyDroppedPrivileges(Identity identity) noexcept
		    : identity_(identity) {}

		Identity identity_;
	};

	class ScopedEffectiveIdentity;

	// Changes process credentials. The caller must own a single-threaded process and check
	// Restore().
	[[nodiscard]] auto AssumeEffectiveIdentity(const InvokingUser &user)
	    -> std::expected<ScopedEffectiveIdentity, IdentityError>;

	class ScopedEffectiveIdentity final {
	public:
		ScopedEffectiveIdentity(ScopedEffectiveIdentity &&other) noexcept;
		auto operator=(ScopedEffectiveIdentity &&other) -> ScopedEffectiveIdentity & = delete;
		ScopedEffectiveIdentity(const ScopedEffectiveIdentity &)                     = delete;
		auto operator=(const ScopedEffectiveIdentity &) -> ScopedEffectiveIdentity & = delete;
		~ScopedEffectiveIdentity();

		[[nodiscard]] auto Restore() noexcept -> std::expected<void, IdentityError>;

	private:
		friend auto AssumeEffectiveIdentity(const InvokingUser &user)
		    -> std::expected<ScopedEffectiveIdentity, IdentityError>;

		ScopedEffectiveIdentity(gid_t group, std::vector<gid_t> groups) noexcept;

		gid_t              group_;
		std::vector<gid_t> groups_;
		bool               active_ = true;
	};

}  // namespace howdy::native
