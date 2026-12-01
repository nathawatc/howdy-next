#pragma once

#include "support/passwd_lookup.hpp"

#include <charconv>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include <sys/types.h>

namespace howdy::native {
	inline constexpr auto kSudoUserEnvironmentVariable  = "SUDO_USER";
	inline constexpr auto kSudoUidEnvironmentVariable   = "SUDO_UID";
	inline constexpr auto kSudoGidEnvironmentVariable   = "SUDO_GID";
	inline constexpr auto kDoasUserEnvironmentVariable  = "DOAS_USER";
	inline constexpr auto kPkexecUidEnvironmentVariable = "PKEXEC_UID";

	struct InvokingIdentityResult;

	namespace support_testing {
		class InvokingUserTestAccess;
	}  // namespace support_testing

	class InvokingUser final {
	public:
		~InvokingUser()                                            = default;
		InvokingUser(InvokingUser &&) noexcept                     = default;
		auto operator=(InvokingUser &&) noexcept -> InvokingUser & = default;
		InvokingUser(const InvokingUser &)                         = delete;
		auto operator=(const InvokingUser &) -> InvokingUser &     = delete;

		[[nodiscard]] auto Uid() const noexcept -> uid_t {
			return record_.uid;
		}

		[[nodiscard]] auto Gid() const noexcept -> gid_t {
			return record_.gid;
		}

		[[nodiscard]] auto Name() const noexcept -> const std::string & {
			return record_.name;
		}

		[[nodiscard]] auto Home() const noexcept -> const std::string & {
			return record_.home;
		}

		[[nodiscard]] auto Shell() const noexcept -> const std::string & {
			return record_.shell;
		}

	private:
		friend auto ResolveInvokingIdentity() -> InvokingIdentityResult;
		friend class support_testing::InvokingUserTestAccess;

		explicit InvokingUser(PasswdRecord record) noexcept
		    : record_(std::move(record)) {}

		PasswdRecord record_;
	};

	enum class InvokingIdentityStatus : std::uint8_t {
		kNoWrapperIdentity,
		kResolved,
		kInvalid,
		kConflicting,
	};

	struct InvokingIdentityResult {
		InvokingIdentityStatus      status = InvokingIdentityStatus::kNoWrapperIdentity;
		std::optional<InvokingUser> user;
	};

	namespace detail {

		template <typename IdType>
		inline auto ParseIdEnv(const char *value) -> std::optional<IdType> {
			if (value == nullptr || *value == '\0') {
				return std::nullopt;
			}
			const std::string_view view(value);
			IdType                 parsed = 0;
			const auto             result = std::from_chars(view.begin(), view.end(), parsed);
			if (result.ec != std::errc{} || result.ptr != view.end()) {
				return std::nullopt;
			}
			return parsed;
		}

	}  // namespace detail

	inline auto ParseUidEnv(const char *value) -> std::optional<uid_t> {
		return detail::ParseIdEnv<uid_t>(value);
	}

	inline auto ParseGidEnv(const char *value) -> std::optional<gid_t> {
		return detail::ParseIdEnv<gid_t>(value);
	}

	// The user who ran howdy through sudo, doas or pkexec, from that wrapper's environment and
	// checked against passwd; more than one wrapper's variables is kConflicting.
	[[nodiscard]] auto ResolveInvokingIdentity() -> InvokingIdentityResult;

}  // namespace howdy::native
