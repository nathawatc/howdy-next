#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace howdy::native {

	// One directory entry name: not empty, not "." or "..", no '/' and no NUL. A name that passes
	// can be joined to a directory without leaving it.
	class PathComponent {
	public:
		[[nodiscard]] static auto Parse(std::string_view text) -> std::optional<PathComponent> {
			if (text.empty() || text == "." || text == ".." || text.contains('/') ||
			    text.contains('\0')) {
				return std::nullopt;
			}
			return PathComponent(std::string(text));
		}

		[[nodiscard]] auto View() const -> std::string_view {
			return text_;
		}

		[[nodiscard]] auto CStr() const noexcept -> const char * {
			return text_.c_str();
		}

	private:
		explicit PathComponent(std::string text)
		    : text_(std::move(text)) {}

		std::string text_;
	};

}  // namespace howdy::native
