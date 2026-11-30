#pragma once

#include <cstdint>
#include <span>
#include <string_view>

namespace howdy::pam {

	// The PAM option values the module accepts and the manual documents. No libpam and no
	// visibility attributes: pam_howdy hides these symbols with --exclude-libs,ALL
	// (pam-module-exports).
	enum class Workaround : std::uint8_t {
		kOff,
		kInput,
		kNative,
		kNativeInput,
	};

	inline constexpr std::string_view kWorkaroundOptionPrefix = "workaround=";
	inline constexpr Workaround       kDefaultWorkaround      = Workaround::kOff;

	struct WorkaroundDescriptor {
		std::string_view value;
		Workaround       workaround;
		std::string_view summary;
	};

	[[nodiscard]] auto WorkaroundCatalog() -> std::span<const WorkaroundDescriptor>;
	[[nodiscard]] auto FindWorkaround(std::string_view value) -> const WorkaroundDescriptor *;

}  // namespace howdy::pam
