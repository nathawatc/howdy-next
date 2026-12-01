#pragma once

#include "compare_privileges/privileges.hpp"
#include "privileges/dependencies.hpp"

#include <expected>
#include <optional>

#include <sys/types.h>

namespace howdy::native::compare_privileges_internal {

	struct __attribute__((visibility("hidden"))) ProcessIdentity {
		uid_t real_uid      = 0;
		uid_t effective_uid = 0;
		uid_t saved_uid     = 0;
		gid_t real_gid      = 0;
		gid_t effective_gid = 0;
		gid_t saved_gid     = 0;
	};

	struct __attribute__((visibility("hidden"))) NobodyIdentity {
		uid_t uid = 0;
		gid_t gid = 0;
	};

	[[nodiscard]] __attribute__((visibility("hidden"))) auto DefaultDependencies()
	    -> ComparePrivilegeDependencies;

	[[nodiscard]] __attribute__((visibility("hidden"))) auto
	LookupNobody(const ComparePrivilegeDependencies &dependencies)
	    -> std::expected<NobodyIdentity, ComparePrivilegeResult>;

	[[nodiscard]] __attribute__((visibility("hidden"))) auto
	FatalVerificationFailure(const ComparePrivilegeDependencies &dependencies)
	    -> ComparePrivilegeResult;

	[[nodiscard]] __attribute__((visibility("hidden"))) auto
	ReadProcessIdentity(const ComparePrivilegeDependencies &dependencies)
	    -> std::optional<ProcessIdentity>;

	[[nodiscard]] __attribute__((visibility("hidden"))) auto
	HandleUnprivilegedCaller(const ComparePrivilegeDependencies &dependencies,
	                         const ProcessIdentity &identity) -> ComparePrivilegeResult;

	[[nodiscard]] __attribute__((visibility("hidden"))) auto
	PrepareCapabilityDrop(const ComparePrivilegeDependencies &dependencies)
	    -> ComparePrivilegeResult;

	[[nodiscard]] __attribute__((visibility("hidden"))) auto
	TransitionIdentity(const ComparePrivilegeDependencies &dependencies, uid_t target_uid,
	                   gid_t target_gid) -> bool;

	[[nodiscard]] __attribute__((visibility("hidden"))) auto
	VerifyDroppedIdentity(const ComparePrivilegeDependencies &dependencies, uid_t target_uid,
	                      gid_t target_gid) -> bool;

}  // namespace howdy::native::compare_privileges_internal
