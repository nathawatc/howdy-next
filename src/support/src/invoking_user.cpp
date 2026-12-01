#include "support/invoking_user.hpp"

#include "support/passwd_lookup.hpp"

#include <cstdlib>
#include <optional>
#include <utility>

namespace howdy::native {

	auto ResolveInvokingIdentity() -> InvokingIdentityResult {
		const char *sudo_user  = std::getenv(kSudoUserEnvironmentVariable);
		const char *sudo_uid   = std::getenv(kSudoUidEnvironmentVariable);
		const char *sudo_gid   = std::getenv(kSudoGidEnvironmentVariable);
		const char *doas_user  = std::getenv(kDoasUserEnvironmentVariable);
		const char *pkexec_uid = std::getenv(kPkexecUidEnvironmentVariable);

		const bool sudo_present =
		    sudo_user != nullptr || sudo_uid != nullptr || sudo_gid != nullptr;
		const bool doas_present   = doas_user != nullptr;
		const bool pkexec_present = pkexec_uid != nullptr;
		const auto wrapper_count  = static_cast<unsigned>(sudo_present) +
		                            static_cast<unsigned>(doas_present) +
		                            static_cast<unsigned>(pkexec_present);
		if (wrapper_count > 1U) {
			return {.status = InvokingIdentityStatus::kConflicting};
		}

		if (wrapper_count == 0U) {
			return {.status = InvokingIdentityStatus::kNoWrapperIdentity};
		}

		if (sudo_present) {
			const auto parsed_uid = ParseUidEnv(sudo_uid);
			const auto parsed_gid = ParseGidEnv(sudo_gid);
			if (sudo_user == nullptr || !parsed_uid.has_value() || !parsed_gid.has_value()) {
				return {.status = InvokingIdentityStatus::kInvalid};
			}

			auto pwd = LookupPasswdByName(sudo_user);
			if (!pwd.has_value() || pwd->name != sudo_user || pwd->uid != *parsed_uid) {
				return {.status = InvokingIdentityStatus::kInvalid};
			}

			// SUDO_GID is the invoking process's group ID and may differ from the
			// account's passwd primary group, for example after newgrp(1).
			pwd->gid = *parsed_gid;
			return {
			    .status = InvokingIdentityStatus::kResolved,
			    .user   = InvokingUser(std::move(*pwd)),
			};
		}

		if (doas_present) {
			if (doas_user == nullptr || *doas_user == '\0') {
				return {.status = InvokingIdentityStatus::kInvalid};
			}

			auto pwd = LookupPasswdByName(doas_user);
			if (!pwd.has_value() || pwd->name != doas_user) {
				return {.status = InvokingIdentityStatus::kInvalid};
			}
			return {
			    .status = InvokingIdentityStatus::kResolved,
			    .user   = InvokingUser(std::move(*pwd)),
			};
		}

		const auto parsed_uid = ParseUidEnv(pkexec_uid);
		if (!parsed_uid.has_value()) {
			return {.status = InvokingIdentityStatus::kInvalid};
		}
		auto pwd = LookupPasswdByUid(*parsed_uid);
		if (!pwd.has_value() || pwd->name.empty()) {
			return {.status = InvokingIdentityStatus::kInvalid};
		}
		return {
		    .status = InvokingIdentityStatus::kResolved,
		    .user   = InvokingUser(std::move(*pwd)),
		};
	}

}  // namespace howdy::native
