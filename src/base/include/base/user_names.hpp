#pragma once

#include "base/ascii.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace howdy::native {

	inline constexpr auto kInvalidUserNameMessage =
	    "Invalid user name. Refusing to use an unsafe model file path.";

	// A user's model file is named `<user><kUserModelFileSuffix>`.
	inline constexpr std::string_view kUserModelFileSuffix = ".dat";

	// The longest user name whose model file name still fits in NAME_MAX (255 bytes).
	inline constexpr std::size_t kMaxModelUserNameBytes = 255 - kUserModelFileSuffix.size();

	[[nodiscard]] constexpr auto IsValidModelUserName(const std::string_view user) -> bool {
		if (user.empty() || user.size() > kMaxModelUserNameBytes) {
			return false;
		}

		if (user.front() == '.' || user.front() == '-' || user.contains("..")) {
			return false;
		}

		return std::ranges::all_of(user, [](const char raw) -> bool {
			return raw != '/' && raw != '\\' && !IsAsciiSpace(raw) && !IsAsciiControl(raw);
		});
	}

	class ModelUserName final {
	public:
		ModelUserName(const ModelUserName &)                     = default;
		auto operator=(const ModelUserName &) -> ModelUserName & = default;

		ModelUserName(ModelUserName &&other) noexcept
		    : user_(std::exchange(other.user_, {})) {}

		auto operator=(ModelUserName &&other) noexcept -> ModelUserName & {
			user_ = std::exchange(other.user_, {});
			return *this;
		}

		~ModelUserName() = default;

		[[nodiscard]] static auto Parse(std::string_view user) -> std::optional<ModelUserName> {
			if (!IsValidModelUserName(user)) {
				return std::nullopt;
			}
			return ModelUserName(std::string(user));
		}

		[[nodiscard]] auto Get() const noexcept -> const std::string & {
			return user_;
		}

	private:
		explicit ModelUserName(std::string user)
		    : user_(std::move(user)) {}

		std::string user_;
	};

}  // namespace howdy::native
