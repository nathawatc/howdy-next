#pragma once

#include "support/file_security.hpp"
#include "support/file_security/validation_root.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <string_view>
#include <utility>

#include <sys/stat.h>
#include <sys/types.h>

namespace howdy::native {

	// The type, owner, no group/world write, and (for files) single-link rules every secure path
	// check applies to one stat.
	[[nodiscard]] auto CheckSecurePathStat(const struct stat &stat, SecurePathKind kind,
	                                       const std::filesystem::path &path,
	                                       std::string_view             label,
	                                       std::optional<uid_t> owner_uid = DefaultSecureOwnerUid())
	    -> SecurePathCheckResult;

}  // namespace howdy::native

namespace howdy::native::file_security_internal {

	enum class TreeTargetKind : std::uint8_t {
		kDirectory,
		kFile,
	};

	// A single-node target parsed once at the boundary: absolute, NUL-free, '..'-free, with
	// trailing separators and '.' stripped for directories (so lstat refuses a symlink leaf) and
	// rejected for files.
	class PathTarget {
	public:
		[[nodiscard]] static auto Parse(const std::filesystem::path &path, std::string_view label,
		                                TreeTargetKind kind)
		    -> std::expected<PathTarget, SecurePathCheckResult>;

		[[nodiscard]] auto Path() const -> const std::filesystem::path & {
			return path_;
		}

	private:
		explicit PathTarget(std::filesystem::path path)
		    : path_(std::move(path)) {}

		std::filesystem::path path_;
	};

	// A directory-tree target parsed once at the boundary: the validation root it is checked from
	// and the components below it. Holding one proves the target was absolute, NUL-free and
	// '..'-free (so normalizing folded only '.' and repeated separators) and lies inside its root;
	// the tree check and tree creation both take one, so they accept exactly the same targets.
	class TreeTarget {
	public:
		// `label` names the target in the refusal. error_code stays 0 like other policy
		// refusals: callers treat nonzero codes as I/O failures and print a generic message.
		[[nodiscard]] static auto Parse(const std::filesystem::path &path, std::string_view label,
		                                const ValidationRoot &validation_root,
		                                TreeTargetKind        kind = TreeTargetKind::kDirectory)
		    -> std::expected<TreeTarget, SecurePathCheckResult>;

		// The root, without trailing separators so lstat still refuses a symlink root.
		[[nodiscard]] auto Root() const -> const std::filesystem::path & {
			return root_;
		}

		// The directories below Root(), with no "." or empty component. For a file target this
		// walk ends at its parent.
		[[nodiscard]] auto Relative() const -> const std::filesystem::path & {
			return relative_;
		}

		// The whole target as Root() / Relative() spells it.
		[[nodiscard]] auto Leaf() const -> const std::filesystem::path & {
			return leaf_;
		}

	private:
		TreeTarget() = default;

		std::filesystem::path root_;
		std::filesystem::path relative_;
		std::filesystem::path leaf_;
	};

}  // namespace howdy::native::file_security_internal
