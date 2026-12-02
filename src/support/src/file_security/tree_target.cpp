#include "file_security/internal.hpp"
#include "support/file_security.hpp"
#include "support/file_security/validation_root.hpp"

#include <algorithm>
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>

namespace howdy::native::file_security_internal {

	namespace {

		auto Refusal(std::string message) -> std::unexpected<SecurePathCheckResult> {
			return std::unexpected(SecurePathCheckResult{
			    .ok            = false,
			    .error_message = std::move(message),
			    .error_code    = 0,
			});
		}

		auto HasDotDot(const std::filesystem::path &path) -> bool {
			return std::ranges::any_of(path, [](const std::filesystem::path &component) -> bool {
				return component == "..";
			});
		}

		// Strips trailing separators and "." so lstat still refuses a symlink at the end.
		auto WithoutTrailingSeparators(std::filesystem::path path) -> std::filesystem::path {
			while (path != path.root_path() &&
			       (path.filename().empty() || path.filename() == ".")) {
				path = path.parent_path();
			}
			return path;
		}

		auto ParseTargetPath(const std::filesystem::path &path, std::string_view label,
		                     TreeTargetKind kind)
		    -> std::expected<std::filesystem::path, SecurePathCheckResult> {
			if (path.native().contains('\0')) {
				// Printing the path would truncate it at the NUL, so omit it.
				return Refusal(std::string(label) + " must not contain NUL");
			}
			if (!path.is_absolute()) {
				return Refusal(std::string(label) + " must be absolute: " + path.string());
			}
			// '..' is refused rather than normalized: lexical collapsing would let creation build
			// a directory the check then refuses, and a symlinked ancestor makes the collapse lie.
			if (HasDotDot(path)) {
				return Refusal(std::string(label) + " must not contain '..': " + path.string());
			}
			if (kind == TreeTargetKind::kFile) {
				// Inspect the original leaf. Normalizing first would hide a trailing "/.".
				if (const auto file_name = path.filename(); file_name.empty() || file_name == ".") {
					return Refusal(std::string(label) + " must name a file: " + path.string());
				}
				return path.lexically_normal();
			}
			return WithoutTrailingSeparators(path.lexically_normal());
		}

	}  // namespace

	auto PathTarget::Parse(const std::filesystem::path &path, std::string_view label,
	                       TreeTargetKind kind)
	    -> std::expected<PathTarget, SecurePathCheckResult> {
		auto parsed = ParseTargetPath(path, label, kind);
		if (!parsed) {
			return std::unexpected(std::move(parsed.error()));
		}
		return PathTarget(std::move(*parsed));
	}

	auto TreeTarget::Parse(const std::filesystem::path &path, std::string_view label,
	                       const ValidationRoot &validation_root, TreeTargetKind kind)
	    -> std::expected<TreeTarget, SecurePathCheckResult> {
		const auto normalized = ParseTargetPath(path, label, kind);
		if (!normalized) {
			return std::unexpected(normalized.error());
		}

		std::filesystem::path root = validation_root.path;
		if (root.empty()) {
			root = normalized->root_path().empty() ? std::filesystem::path("/")
			                                       : normalized->root_path();
		}
		const auto outside = [&label] -> std::unexpected<SecurePathCheckResult> {
			return Refusal(std::string(label) + ": target outside validation boundary");
		};
		if (!root.is_absolute() || root.native().contains('\0') || HasDotDot(root)) {
			return outside();
		}
		// Both are '..'-free here, so normalizing only folds '.' and repeated separators; it keeps
		// a target and root that spell the same directory differently from looking disjoint.
		root          = WithoutTrailingSeparators(root.lexically_normal());
		auto relative = normalized->lexically_relative(root);
		if (relative.empty() || HasDotDot(relative)) {
			return outside();
		}

		std::filesystem::path file_name;
		if (kind == TreeTargetKind::kFile) {
			if (relative == ".") {
				return outside();
			}
			file_name = normalized->filename();
			relative  = relative.parent_path();
		}

		TreeTarget target;
		target.root_ = std::move(root);
		target.leaf_ = target.root_;
		for (const auto &component : relative) {
			if (component.empty() || component == ".") {
				continue;
			}
			target.relative_ /= component;
			target.leaf_ /= component;
		}
		if (kind == TreeTargetKind::kFile) {
			target.leaf_ /= file_name;
		}
		return target;
	}

}  // namespace howdy::native::file_security_internal
