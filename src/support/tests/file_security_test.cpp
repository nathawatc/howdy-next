#include "base/bit_flags.hpp"
#include "support/file_security.hpp"
#include "support/file_security/validation_root.hpp"
#include "test_outcome.hpp"
#include "test_support.hpp"

#include <array>
#include <cerrno>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>

#include <fcntl.h>
#include <stdlib.h>
#include <unistd.h>

#include <sys/stat.h>
#include <sys/types.h>

namespace {

	using howdy::native::CreateSecureDirectoryTree;
	using howdy::test::Expect;
	using howdy::test::WriteFile;

	auto BoundaryChecks(const std::filesystem::path &fixture) -> bool {
		namespace fs = std::filesystem;
		using howdy::native::CheckSecureRootOwnedDirectoryTree;
		using howdy::native::file_security_internal::ValidationRoot;
		const auto outside = fixture / "world-writable";
		const auto root    = outside / "boundary";
		const auto child   = root / "child";
		const auto nested  = child / "nested";
		fs::create_directories(nested);
		fs::create_directory(outside / "boundary-sibling");
		bool ok =
		    Expect(chmod(outside.c_str(), 01777) == 0, "world-writable sticky external ancestor");
		ok &= Expect(chmod(root.c_str(), 0700) == 0 && chmod(child.c_str(), 0700) == 0 &&
		                 chmod(nested.c_str(), 0700) == 0,
		             "secure controlled boundary tree");
		const ValidationRoot boundary{root};
		const auto check = [&](const fs::path &target) -> howdy::native::SecurePathCheckResult {
			return CheckSecureRootOwnedDirectoryTree(target, "Boundary directory", geteuid(),
			                                         boundary);
		};
		ok &= Expect(check(root).ok, "boundary equal to target is checked and accepted");
		ok &= Expect(check(child).ok, "secure child ignores external writable ancestor");
		ok &= Expect(check(nested).ok, "secure nested child is accepted");
		ok &= Expect(check(root / "." / "child" / "nested" / "").ok,
		             "dot and trailing separator preserve containment");
		ok &= Expect(check(fs::path("/.") / root.relative_path() / "child").ok,
		             "dot before the boundary is folded as tree creation folds it");
		ok &= Expect(CheckSecureRootOwnedDirectoryTree(child, "Boundary", geteuid(),
		                                               {outside / "." / "boundary"})
		                 .ok,
		             "dot inside the boundary path is folded too");
		ok &= Expect(check(outside).error_message.contains("outside validation boundary"),
		             "target outside boundary is rejected");
		ok &= Expect(check(outside / "boundary-sibling")
		                 .error_message.contains("outside validation boundary"),
		             "same-prefix sibling is rejected");
		const auto parent_escape = check(root / ".." / "boundary-sibling");
		ok &= Expect(!parent_escape.ok && parent_escape.error_code == 0 &&
		                 parent_escape.error_message.contains("must not contain '..'"),
		             "parent escape is rejected");
		const auto parent_inside = check(child / ".." / "child");
		ok &= Expect(!parent_inside.ok && parent_inside.error_code == 0 &&
		                 parent_inside.error_message.contains("must not contain '..'"),
		             "parent component is rejected even when it returns inside");
		ok &= Expect(!check("child").ok, "custom boundary rejects relative target");
		ok &= Expect(!CheckSecureRootOwnedDirectoryTree(child, "Boundary", std::nullopt,
		                                                {root / ".." / "boundary"})
		                  .ok,
		             "boundary containing parent component is rejected");
		ok &= Expect(
		    !CheckSecureRootOwnedDirectoryTree(child, "Boundary", std::nullopt, {"relative"}).ok,
		    "relative boundary is rejected");
		ok &= Expect(!check(fs::path(root.string() + std::string(1, '\0') + "/child")).ok,
		             "embedded NUL is rejected");
		ok &= Expect(chmod(root.c_str(), 0777) == 0, "make boundary insecure");
		ok &= Expect(!check(root).ok && !check(nested).ok,
		             "insecure boundary is rejected including equality");
		ok &= Expect(chmod(root.c_str(), 0700) == 0, "restore boundary");
		ok &= Expect(chmod(child.c_str(), 0775) == 0, "make intermediate insecure");
		ok &= Expect(!check(nested).ok, "insecure intermediate is rejected");
		ok &= Expect(chmod(child.c_str(), 0700) == 0, "restore intermediate");
		fs::create_directory_symlink(outside, root / "escape");
		fs::create_directory_symlink(child, root / "inside-link");
		fs::create_directory_symlink(root, outside / "root-link");
		ok &= Expect(!check(root / "escape" / "boundary-sibling").ok, "symlink escape is rejected");
		ok &= Expect(!check(root / "inside-link" / "nested").ok,
		             "internal directory symlink is rejected");
		ok &= Expect(!check(root / "inside-link" / "").ok && !check(root / "inside-link" / ".").ok,
		             "symlink leaf is rejected with trailing separator or dot");
		for (const auto &suffix : {fs::path{}, fs::path{"."}}) {
			const auto link =
			    suffix.empty() ? outside / "root-link" : outside / "root-link" / suffix;
			ok &= Expect(
			    !CheckSecureRootOwnedDirectoryTree(link, "Boundary", std::nullopt, {link}).ok,
			    "symlink boundary is rejected including trailing dot");
		}
		const auto production = CheckSecureRootOwnedDirectoryTree(nested, "Boundary", std::nullopt);
		const auto full_root =
		    CheckSecureRootOwnedDirectoryTree(nested, "Boundary", std::nullopt, {"/"});
		ok &= Expect(!production.ok && !full_root.ok &&
		                 production.error_message == full_root.error_message,
		             "default wrapper still walks from filesystem root and rejects external "
		             "writable ancestor");
		const auto relative_target = nested.lexically_relative(fs::current_path());
		const auto prod_relative =
		    CheckSecureRootOwnedDirectoryTree(relative_target, "Boundary", std::nullopt);
		ok &= Expect(!prod_relative.ok && prod_relative.error_code == 0 &&
		                 prod_relative.error_message ==
		                     "Boundary must be absolute: " + relative_target.string(),
		             "default root rejects relative target instead of skipping ancestors");
		const auto prod_dotdot =
		    CheckSecureRootOwnedDirectoryTree(nested / ".." / "nested", "Boundary", std::nullopt);
		ok &= Expect(!prod_dotdot.ok && prod_dotdot.error_code == 0 &&
		                 prod_dotdot.error_message.contains("must not contain '..'") &&
		                 prod_dotdot.error_message.contains(nested.string()),
		             "default root rejects parent component traversal");
		const auto prod_nul = CheckSecureRootOwnedDirectoryTree(
		    fs::path(nested.string() + std::string(1, '\0') + "/child"), "Boundary", std::nullopt);
		ok &= Expect(!prod_nul.ok && prod_nul.error_code == 0 &&
		                 prod_nul.error_message == "Boundary must not contain NUL",
		             "default root rejects embedded NUL");
		return ok;
	}

	auto SecureFile(const std::filesystem::path &path,
	                std::optional<uid_t>         owner_uid = std::nullopt)
	    -> howdy::native::SecurePathCheckResult {
		return howdy::native::CheckSecureRootOwnedFile(path, "Test file", owner_uid);
	}

	auto SecureFd(int fd, const std::filesystem::path &path,
	              std::optional<uid_t> owner_uid = std::nullopt)
	    -> howdy::native::SecurePathCheckResult {
		return howdy::native::CheckSecureRootOwnedFd(fd, path, "Test file", owner_uid);
	}

	auto SecureDir(const std::filesystem::path &path, std::optional<uid_t> owner_uid = std::nullopt)
	    -> howdy::native::SecurePathCheckResult {
		return howdy::native::CheckSecureRootOwnedDirectory(path, "Test directory", owner_uid);
	}

	auto SecureDirTree(const std::filesystem::path &path,
	                   std::optional<uid_t>         owner_uid = std::nullopt)
	    -> howdy::native::SecurePathCheckResult {
		return howdy::native::CheckSecureRootOwnedDirectoryTree(
		    path, "Test directory tree", owner_uid,
		    {std::filesystem::current_path() / "howdy-file-security-test"});
	}

	auto SecureFileWithDirectory(const std::filesystem::path &path,
	                             std::optional<uid_t>         owner_uid = std::nullopt)
	    -> howdy::native::SecurePathCheckResult {
		return howdy::native::CheckSecureRootOwnedFileWithDirectory(
		    path, {.directory = "Test parent directory", .file = "Test file"}, owner_uid,
		    {std::filesystem::current_path() / "howdy-file-security-test"});
	}

	auto SecureFdWithDirectory(int fd, const std::filesystem::path &path)
	    -> howdy::native::SecurePathCheckResult {
		return howdy::native::CheckSecureRootOwnedFdWithDirectory(
		    fd, path, {.directory = "Test parent directory", .file = "Test file"}, std::nullopt,
		    {std::filesystem::current_path() / "howdy-file-security-test"});
	}

	// The parent directory is clean in every case here; only the full path is unsafe.
	auto FileTargetChecks(const std::filesystem::path &safe_file) -> bool {
		const auto nul_path =
		    std::filesystem::path(safe_file.string() + std::string(1, '\0') + "x");
		const auto nul_file = SecureFileWithDirectory(nul_path);
		bool       ok       = Expect(!nul_file.ok && nul_file.error_code == 0 &&
		                                 nul_file.error_message == "Test file must not contain NUL",
		                             "NUL in file name is rejected although the parent is clean");
		const howdy::test::ScopedFd fd(open(safe_file.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW));
		ok &= Expect(fd.Valid() && !SecureFdWithDirectory(fd.Get(), nul_path).ok,
		             "descriptor path with NUL in file name is rejected");
		const auto dotdot_file = SecureFileWithDirectory(safe_file.parent_path() / "..");
		ok &= Expect(!dotdot_file.ok && dotdot_file.error_message.contains("must not contain '..'"),
		             "trailing '..' file component is rejected");
		for (const auto &suffix : {std::filesystem::path{""}, std::filesystem::path{"."}}) {
			const auto named = SecureFileWithDirectory(safe_file / suffix);
			ok &= Expect(!named.ok && named.error_message.contains("must name a file"),
			             "file path ending in a separator or '.' is rejected as malformed");
		}
		return ok;
	}

	auto HasLeafMode(const std::filesystem::path &path) -> bool {
		struct stat st{};
		return stat(path.c_str(), &st) == 0 && howdy::native::MaskedBits(st.st_mode, 0777) == 0750;
	}

	// Target-shape cases for CreateSecureDirectoryTree under temp_root/create-tree.
	auto CreateTreeTargetChecks(const std::filesystem::path &temp_root) -> bool {
		namespace fs           = std::filesystem;
		const auto create_root = temp_root / "create-tree";
		const howdy::native::file_security_internal::ValidationRoot boundary{temp_root};
		std::error_code                                             ec;

		const auto dot_root_leaf = create_root / "dot-root-leaf";
		bool       ok =
		    Expect(CreateSecureDirectoryTree(dot_root_leaf, "Test directory", 0750, 0700, geteuid(),
			                                 {temp_root.parent_path() / "." / temp_root.filename()})
			           .ok,
			       "CreateSecureDirectoryTree accepts a boundary spelled with '.'");
		ok &= Expect(HasLeafMode(dot_root_leaf),
		             "boundary spelled with '.' still gives the leaf its leaf mode");

		const auto dotdot =
		    CreateSecureDirectoryTree(create_root / "sub" / ".." / "dotdot-leaf", "Test directory",
			                          0750, 0700, geteuid(), boundary);
		ok &= Expect(!dotdot.ok && dotdot.error_code == 0 &&
		                 dotdot.error_message.contains("must not contain '..'"),
		             "CreateSecureDirectoryTree rejects '..' like the tree check");
		ok &= Expect(!fs::exists(create_root / "dotdot-leaf", ec) && !ec,
		             "rejected '..' target is not created at its normalized path");

		const auto slash_leaf = create_root / "slash-leaf";
		ok &= Expect(CreateSecureDirectoryTree(slash_leaf / "", "Test directory", 0750, 0700,
		                                       geteuid(), boundary)
		                 .ok,
		             "CreateSecureDirectoryTree accepts trailing separator");
		ok &= Expect(HasLeafMode(slash_leaf), "trailing separator leaf gets leaf mode");
		return ok;
	}

}  // namespace

namespace {

	auto MalformedPathMatrixChecks(const std::filesystem::path &temp_root,
	                               const std::filesystem::path &safe_file,
	                               const std::filesystem::path &safe_dir) -> bool {
		namespace fs = std::filesystem;
		using howdy::native::CheckSecurePath;
		using howdy::native::CheckSecureRootOwnedDirectory;
		using howdy::native::CheckSecureRootOwnedDirectoryTree;
		using howdy::native::CheckSecureRootOwnedFdWithDirectory;
		using howdy::native::CheckSecureRootOwnedFile;
		using howdy::native::CheckSecureRootOwnedFileParent;
		using howdy::native::CheckSecureRootOwnedFileWithDirectory;
		using howdy::native::SecurePathCheckResult;
		using howdy::native::SecurePathKind;
		using howdy::native::SecurePathLabels;
		using howdy::native::file_security_internal::ValidationRoot;

		bool                        ok = true;
		const ValidationRoot        boundary{temp_root};
		const SecurePathLabels      labels{.directory = "Matrix directory", .file = "Matrix file"};
		const howdy::test::ScopedFd safe_fd(
		    open(safe_file.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW));
		ok &= Expect(safe_fd.Valid(), "open safe file for malformed-path matrix");
		if (!safe_fd.Valid()) {
			return false;
		}

		const auto      dir_symlink = temp_root / "matrix-dir-symlink";
		std::error_code ec;
		fs::remove(dir_symlink, ec);
		ec.clear();
		fs::create_directory_symlink(safe_dir, dir_symlink, ec);
		ok &= Expect(!ec, "create directory symlink for malformed-path matrix");

		const auto reject_policy = [](const SecurePathCheckResult &result) -> bool {
			return !result.ok && result.error_code == 0;
		};

		struct PathCase {
			fs::path         path;
			std::string_view name;
		};

		// Universal malformed paths rejected by every public path entry point.
		const auto universal_cases = std::to_array<PathCase>({
		    {.path = fs::path{}, .name = "empty"},
		    {.path = fs::path{"."}, .name = "dot"},
		    {.path = fs::path{".."}, .name = "dotdot"},
		    {.path = fs::path{"relative/target"}, .name = "relative"},
		    {.path = safe_dir / ".." / "safe-dir", .name = "interior dotdot"},
		    {.path = safe_file.parent_path() / "..", .name = "trailing dotdot"},
		    {
		        .path = fs::path(safe_file.string() + std::string(1, '\0') + "x"),
		        .name = "embedded NUL file",
		    },
		    {
		        .path = fs::path(safe_dir.string() + std::string(1, '\0') + "/child"),
		        .name = "embedded NUL dir",
		    },
		});

		for (const auto &entry : universal_cases) {
			const std::string tag(entry.name);
			ok &= Expect(reject_policy(CheckSecurePath(entry.path, SecurePathKind::kRegularFile,
			                                           "Matrix file", std::nullopt)),
			             "CheckSecurePath(file) rejects " + tag);
			ok &= Expect(reject_policy(CheckSecurePath(entry.path, SecurePathKind::kDirectory,
			                                           "Matrix directory", std::nullopt)),
			             "CheckSecurePath(dir) rejects " + tag);
			ok &= Expect(
			    reject_policy(CheckSecureRootOwnedFile(entry.path, "Matrix file", std::nullopt)),
			    "CheckSecureRootOwnedFile rejects " + tag);
			ok &= Expect(reject_policy(CheckSecureRootOwnedDirectory(entry.path, "Matrix directory",
			                                                         std::nullopt)),
			             "CheckSecureRootOwnedDirectory rejects " + tag);
			ok &= Expect(reject_policy(CheckSecureRootOwnedDirectoryTree(
			                 entry.path, "Matrix directory", std::nullopt, boundary)),
			             "CheckSecureRootOwnedDirectoryTree rejects " + tag);
			ok &= Expect(reject_policy(CreateSecureDirectoryTree(
			                 entry.path, "Matrix directory", 0700, 0700, std::nullopt, boundary)),
			             "CreateSecureDirectoryTree rejects " + tag);
			ok &= Expect(reject_policy(CheckSecureRootOwnedFileParent(entry.path, labels,
			                                                          std::nullopt, boundary)),
			             "CheckSecureRootOwnedFileParent rejects " + tag);
			ok &= Expect(reject_policy(CheckSecureRootOwnedFileWithDirectory(
			                 entry.path, labels, std::nullopt, boundary)),
			             "CheckSecureRootOwnedFileWithDirectory rejects " + tag);
			ok &= Expect(reject_policy(CheckSecureRootOwnedFdWithDirectory(
			                 safe_fd.Get(), entry.path, labels, std::nullopt, boundary)),
			             "CheckSecureRootOwnedFdWithDirectory rejects " + tag);
		}

		// File-only malformed paths: root, double-slash, trailing slash, trailing "/.".
		const auto file_only_cases = std::to_array<PathCase>({
		    {.path = fs::path{"/"}, .name = "root"},
		    {.path = fs::path{"//"}, .name = "double slash"},
		    {.path = safe_file / "", .name = "trailing slash"},
		    {.path = safe_file / ".", .name = "trailing dot"},
		});

		for (const auto &entry : file_only_cases) {
			const std::string tag(entry.name);
			ok &= Expect(reject_policy(CheckSecurePath(entry.path, SecurePathKind::kRegularFile,
			                                           "Matrix file", std::nullopt)),
			             "CheckSecurePath(file) rejects " + tag);
			ok &= Expect(
			    reject_policy(CheckSecureRootOwnedFile(entry.path, "Matrix file", std::nullopt)),
			    "CheckSecureRootOwnedFile rejects " + tag);
			ok &= Expect(reject_policy(CheckSecureRootOwnedFileParent(entry.path, labels,
			                                                          std::nullopt, boundary)),
			             "CheckSecureRootOwnedFileParent rejects " + tag);
			ok &= Expect(reject_policy(CheckSecureRootOwnedFileWithDirectory(
			                 entry.path, labels, std::nullopt, boundary)),
			             "CheckSecureRootOwnedFileWithDirectory rejects " + tag);
			ok &= Expect(reject_policy(CheckSecureRootOwnedFdWithDirectory(
			                 safe_fd.Get(), entry.path, labels, std::nullopt, boundary)),
			             "CheckSecureRootOwnedFdWithDirectory rejects " + tag);
		}

		// Symlink directory leaf with and without trailing "/" or "/." must be refused by every
		// directory entry point (including single-node CheckSecurePath /
		// CheckSecureRootOwnedDirectory).
		const auto symlink_dir_cases = std::to_array<PathCase>({
		    {.path = dir_symlink, .name = "symlink dir"},
		    {.path = dir_symlink / "", .name = "symlink dir with trailing slash"},
		    {.path = dir_symlink / ".", .name = "symlink dir with trailing dot"},
		});

		for (const auto &entry : symlink_dir_cases) {
			const std::string tag(entry.name);
			ok &= Expect(reject_policy(CheckSecurePath(entry.path, SecurePathKind::kDirectory,
			                                           "Matrix directory", std::nullopt)),
			             "CheckSecurePath(dir) rejects " + tag);
			ok &= Expect(reject_policy(CheckSecureRootOwnedDirectory(entry.path, "Matrix directory",
			                                                         std::nullopt)),
			             "CheckSecureRootOwnedDirectory rejects " + tag);
			ok &= Expect(reject_policy(CheckSecureRootOwnedDirectoryTree(
			                 entry.path, "Matrix directory", std::nullopt, boundary)),
			             "CheckSecureRootOwnedDirectoryTree rejects " + tag);
			ok &= Expect(reject_policy(CreateSecureDirectoryTree(
			                 entry.path, "Matrix directory", 0700, 0700, std::nullopt, boundary)),
			             "CreateSecureDirectoryTree rejects " + tag);
		}

		// Out-of-root targets are rejected by all boundary-checked tree entry points.
		const auto out_of_root_cases = std::to_array<PathCase>({
		    {.path = fs::path{"/"}, .name = "root outside boundary"},
		    {.path = fs::path{"//"}, .name = "double slash outside boundary"},
		    {
		        .path = fs::path{"/tmp/howdy-outside-matrix"},
		        .name = "unrelated path outside boundary",
		    },
		});

		for (const auto &entry : out_of_root_cases) {
			const std::string tag(entry.name);
			ok &= Expect(reject_policy(CheckSecureRootOwnedDirectoryTree(
			                 entry.path, "Matrix directory", std::nullopt, boundary)),
			             "CheckSecureRootOwnedDirectoryTree rejects " + tag);
			ok &= Expect(reject_policy(CreateSecureDirectoryTree(
			                 entry.path, "Matrix directory", 0700, 0700, std::nullopt, boundary)),
			             "CreateSecureDirectoryTree rejects " + tag);
			ok &= Expect(reject_policy(CheckSecureRootOwnedFileParent(entry.path, labels,
			                                                          std::nullopt, boundary)),
			             "CheckSecureRootOwnedFileParent rejects " + tag);
			ok &= Expect(reject_policy(CheckSecureRootOwnedFileWithDirectory(
			                 entry.path, labels, std::nullopt, boundary)),
			             "CheckSecureRootOwnedFileWithDirectory rejects " + tag);
			ok &= Expect(reject_policy(CheckSecureRootOwnedFdWithDirectory(
			                 safe_fd.Get(), entry.path, labels, std::nullopt, boundary)),
			             "CheckSecureRootOwnedFdWithDirectory rejects " + tag);
		}

		fs::remove(dir_symlink, ec);
		return ok;
	}

	auto ReadOnlyFdChecks(const std::filesystem::path &fixture) -> bool {
		using howdy::native::CheckReadOnlyFd;
		using howdy::test::ScopedFd;
		bool       ok   = true;
		const auto file = fixture / "read-only-fd";
		ok &= Expect(WriteFile(file, "content"), "write read-only fd fixture");

		const ScopedFd read_only(open(file.c_str(), O_RDONLY | O_CLOEXEC));
		ok &= Expect(CheckReadOnlyFd(read_only.Get(), file, "Test file").ok,
		             "read-only descriptor is accepted");

		const ScopedFd read_write(open(file.c_str(), O_RDWR | O_CLOEXEC));
		const auto     read_write_result = CheckReadOnlyFd(read_write.Get(), file, "Test file");
		ok &= Expect(!read_write_result.ok &&
		                 read_write_result.error_message ==
		                     "Test file must be open read-only: " + file.string(),
		             "read-write descriptor is rejected");

		const ScopedFd write_only(open(file.c_str(), O_WRONLY | O_CLOEXEC));
		ok &= Expect(!CheckReadOnlyFd(write_only.Get(), file, "Test file").ok,
		             "write-only descriptor is rejected");

		// O_PATH reports an O_RDONLY access mode, so only the O_PATH flag shows it cannot read.
		const ScopedFd path_only(open(file.c_str(), O_PATH | O_CLOEXEC));
		ok &= Expect(path_only.Valid() && !CheckReadOnlyFd(path_only.Get(), file, "Test file").ok,
		             "O_PATH descriptor is rejected");

		const auto invalid = CheckReadOnlyFd(-1, file, "Test file");
		ok &= Expect(!invalid.ok && invalid.error_code == EBADF, "negative descriptor is EBADF");

		const int closed_fd = open(file.c_str(), O_RDONLY | O_CLOEXEC);
		ok &= Expect(closed_fd >= 0 && close(closed_fd) == 0, "open and close a descriptor");
		const auto closed = CheckReadOnlyFd(closed_fd, file, "Test file");
		ok &= Expect(!closed.ok && closed.error_code == EBADF, "closed descriptor is EBADF");
		return ok;
	}

	auto TestPermissions() -> int {
		namespace fs = std::filesystem;
		if (geteuid() == 0) {
			return howdy::test::Skip("directory search and creation denial require a non-root user")
			    .exit_code;
		}
		auto root = (fs::current_path() / "howdy-file-security-permissions-XXXXXX").string();
		if (!Expect(mkdtemp(root.data()) != nullptr, "create file permissions fixture")) {
			return 1;
		}
		const howdy::test::TemporaryDirectory                       temp_guard(root);
		const auto                                                 &temp_root = temp_guard.Path();
		bool                                                        ok        = true;
		const howdy::native::file_security_internal::ValidationRoot boundary{temp_root};
		const auto closed_parent = temp_root / "closed-parent";
		const auto closed_file   = closed_parent / "closed-file";
		fs::create_directory(closed_parent);
		ok &= Expect(WriteFile(closed_file, "content"), "write file under closed parent");
		ok &= Expect(chmod(closed_parent.c_str(), 0000) == 0, "remove parent search permission");
		const auto closed_result = howdy::native::CheckSecureRootOwnedFileWithDirectory(
		    closed_file, {.directory = "Test parent directory", .file = "Test file"}, std::nullopt,
		    boundary);
		ok &= Expect(!closed_result.ok && closed_result.error_code == EACCES,
		             "checks fail closed on denied search");
		ok &= Expect(chmod(closed_parent.c_str(), 0755) == 0, "restore closed parent mode");

		const auto readonly_parent = temp_root / "readonly-create-parent";
		fs::create_directory(readonly_parent);
		ok &= Expect(chmod(readonly_parent.c_str(), 0500) == 0,
		             "create read-only parent for mkdirat errno check");
		const auto mkdir_result = CreateSecureDirectoryTree(
		    readonly_parent / "child", "Readonly child directory", 0750, 0700, geteuid(), boundary);
		ok &= Expect(!mkdir_result.ok && mkdir_result.error_code == EACCES,
		             "CreateSecureDirectoryTree preserves EACCES when mkdirat fails");
		ok &= Expect(chmod(readonly_parent.c_str(), 0700) == 0, "restore read-only parent mode");
		return ok ? 0 : 1;
	}

}  // namespace

auto main(int argc, char **argv) -> int {
	if (argc != 1) {
		return argc == 2 && std::string_view(std::span(argv, 2U).back()) == "--permissions"
		           ? TestPermissions()
				   : 1;
	}
	namespace fs = std::filesystem;

	bool            ok        = true;
	const auto      temp_root = fs::current_path() / "howdy-file-security-test";
	std::error_code ec;
	fs::remove_all(temp_root, ec);
	fs::create_directories(temp_root, ec);
	ok &= Expect(!ec, "create temp root");
	ok &= Expect(chmod(temp_root.c_str(), 0700) == 0, "secure fixture boundary");
	ok &= BoundaryChecks(temp_root);
	ok &= ReadOnlyFdChecks(temp_root);

	const auto safe_file = temp_root / "safe-file";
	const auto safe_dir  = temp_root / "safe-dir";
	ok &= Expect(WriteFile(safe_file, "safe"), "write safe file");
	fs::create_directory(safe_dir, ec);
	ok &= Expect(!ec, "create safe dir");

	ok &= Expect(SecureFile(safe_file).ok, "safe regular file is accepted");
	ok &= Expect(SecureDir(safe_dir).ok, "safe directory is accepted");
	ok &= MalformedPathMatrixChecks(temp_root, safe_file, safe_dir);

	const auto        wrong_owner = static_cast<uid_t>(geteuid() == 0 ? 1 : 0);
	const char *const owner_text  = "must be owned by UID";
	ok &= Expect(SecureFile(safe_file, geteuid()).ok && SecureDir(safe_dir, geteuid()).ok,
	             "matching owner is accepted by path checks");
	ok &= Expect(SecureFile(safe_file, wrong_owner).error_message.contains(owner_text),
	             "file with wrong owner is rejected");
	ok &= Expect(SecureDir(safe_dir, wrong_owner).error_message.contains(owner_text),
	             "directory with wrong owner is rejected");
	ok &= Expect(SecureDirTree(safe_dir, wrong_owner).error_message.contains(owner_text),
	             "directory tree with wrong owner is rejected");
	ok &= Expect(SecureFileWithDirectory(safe_file, wrong_owner).error_message.contains(owner_text),
	             "file with directory and wrong owner is rejected");

	int const safe_fd = open(safe_file.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	ok &= Expect(safe_fd >= 0, "open safe file descriptor");
	if (safe_fd >= 0) {
		ok &= Expect(SecureFd(safe_fd, safe_file).ok, "safe descriptor is accepted");
		ok &= Expect(!SecureFd(safe_fd, safe_file, static_cast<uid_t>(geteuid() == 0 ? 1 : 0)).ok,
		             "descriptor with wrong owner is rejected");
		ok &= Expect(SecureFdWithDirectory(safe_fd, safe_file).ok,
		             "safe descriptor with directory is accepted");
		close(safe_fd);
	}
	errno                 = EACCES;
	const auto invalid_fd = SecureFd(-1, safe_file);
	ok &= Expect(!invalid_fd.ok && invalid_fd.error_code == EBADF,
	             "invalid descriptor is rejected with EBADF");

	ok &= Expect(chmod(safe_file.c_str(), 0664) == 0, "make file group-writable");
	ok &= Expect(!SecureFile(safe_file).ok, "group-writable file is rejected");
	int const group_writable_fd = open(safe_file.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	ok &= Expect(group_writable_fd >= 0, "open group-writable file descriptor");
	if (group_writable_fd >= 0) {
		ok &= Expect(!SecureFd(group_writable_fd, safe_file).ok,
		             "group-writable descriptor is rejected");
		close(group_writable_fd);
	}
	ok &= Expect(chmod(safe_file.c_str(), 0644) == 0, "restore file mode");

	ok &= Expect(chmod(safe_file.c_str(), 0666) == 0, "make file world-writable");
	ok &= Expect(!SecureFile(safe_file).ok, "world-writable file is rejected");
	ok &= Expect(chmod(safe_file.c_str(), 0644) == 0, "restore file mode after world writable");

	ok &= Expect(chmod(safe_dir.c_str(), 0775) == 0, "make dir group-writable");
	ok &= Expect(!SecureDir(safe_dir).ok, "group-writable directory is rejected");
	ok &= Expect(chmod(safe_dir.c_str(), 0755) == 0, "restore dir mode");

	ok &= Expect(chmod(safe_dir.c_str(), 0777) == 0, "make dir world-writable");
	ok &= Expect(!SecureDir(safe_dir).ok, "world-writable directory is rejected");
	ok &= Expect(chmod(safe_dir.c_str(), 0755) == 0, "restore dir mode after world writable");

	int const dir_fd = open(safe_dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
	ok &= Expect(dir_fd >= 0, "open directory descriptor");
	if (dir_fd >= 0) {
		ok &= Expect(howdy::native::CheckSecureFd(dir_fd, howdy::native::SecurePathKind::kDirectory,
		                                          safe_dir, "Test directory", std::nullopt)
		                 .ok,
		             "directory descriptor is accepted for directory check");
		ok &= Expect(!SecureFd(dir_fd, safe_dir).ok,
		             "directory descriptor is rejected for regular file check");
		close(dir_fd);
	}

	const auto symlink_path = temp_root / "file-symlink";
	fs::remove(symlink_path, ec);
	ec.clear();
	fs::create_symlink(safe_file, symlink_path);
	ok &= Expect(!SecureFile(symlink_path).ok, "symlink is rejected");

	const auto hardlink_path = temp_root / "file-hardlink";
	fs::remove(hardlink_path, ec);
	ec.clear();
	ok &= Expect(link(safe_file.c_str(), hardlink_path.c_str()) == 0, "create hardlink");
	ok &=
	    Expect(!SecureFile(safe_file).ok, "hardlinked regular file is rejected by current policy");
	int const hardlink_fd = open(safe_file.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	ok &= Expect(hardlink_fd >= 0, "open hardlinked file descriptor");
	if (hardlink_fd >= 0) {
		ok &= Expect(!SecureFd(hardlink_fd, safe_file).ok,
		             "hardlinked descriptor is rejected by current policy");
		close(hardlink_fd);
	}
	fs::remove(hardlink_path, ec);
	ec.clear();
	ok &= Expect(SecureFile(safe_file).ok, "file is accepted after hardlink removal");
	ok &= FileTargetChecks(safe_file);

	const auto missing_file = temp_root / "missing-file";
	ok &= Expect(!SecureFile(missing_file).ok, "missing file is rejected");

	const auto missing_parent_file = temp_root / "missing-parent" / "config.ini";
	ok &= Expect(!SecureFileWithDirectory(missing_parent_file).ok,
	             "missing parent directory is rejected before file use");

	const auto insecure_parent = temp_root / "insecure-parent";
	const auto child_dir       = insecure_parent / "child";
	fs::create_directories(child_dir, ec);
	ok &= Expect(!ec, "create insecure parent tree");
	ok &= Expect(chmod(insecure_parent.c_str(), 0777) == 0, "make ancestor world-writable");
	ok &= Expect(!SecureDirTree(child_dir).ok, "insecure ancestor directory is rejected");
	const auto child_file = child_dir / "config.ini";
	ok &= Expect(WriteFile(child_file, "content"), "write file under insecure dir");
	ok &= Expect(!SecureFileWithDirectory(child_file).ok,
	             "file under insecure directory is rejected");
	ok &= Expect(chmod(insecure_parent.c_str(), 0755) == 0, "restore ancestor mode");

	const auto real_dir     = temp_root / "real-dir";
	const auto real_file    = real_dir / "model.dat";
	const auto symlink_dir  = temp_root / "symlink-dir";
	const auto linked_child = symlink_dir / "model.dat";
	fs::create_directories(real_dir, ec);
	ok &= Expect(!ec, "create real symlink target directory");
	ok &= Expect(WriteFile(real_file, "content"), "write symlink target child file");
	fs::remove(symlink_dir, ec);
	ec.clear();
	fs::create_directory_symlink(real_dir, symlink_dir);
	ok &= Expect(!SecureFileWithDirectory(linked_child).ok,
	             "directory traversal through symlink is rejected");

	const auto create_root = temp_root / "create-tree";
	const auto create_leaf = create_root / "sub" / "leaf";
	const howdy::native::file_security_internal::ValidationRoot create_boundary{temp_root};

	const auto created = howdy::native::CreateSecureDirectoryTree(
	    create_leaf, "Test directory", 0750, 0700, geteuid(), create_boundary);
	ok &= Expect(created.ok, "CreateSecureDirectoryTree creates nested tree");

	struct stat leaf_stat{};
	struct stat sub_stat{};
	ok &= Expect(stat(create_leaf.c_str(), &leaf_stat) == 0, "stat created leaf directory");
	ok &= Expect(stat((create_root / "sub").c_str(), &sub_stat) == 0, "stat created sub directory");
	ok &= Expect(howdy::native::MaskedBits(leaf_stat.st_mode, 0777) == 0750,
	             "created leaf mode is 0750");
	ok &= Expect(howdy::native::MaskedBits(sub_stat.st_mode, 0777) == 0700,
	             "created sub ancestor mode is 0700");

	const auto recreated = howdy::native::CreateSecureDirectoryTree(
	    create_leaf, "Test directory", 0750, 0700, geteuid(), create_boundary);
	ok &= Expect(recreated.ok, "CreateSecureDirectoryTree is idempotent on existing tree");

	ok &= CreateTreeTargetChecks(temp_root);

	const auto bad_root = temp_root / "bad-tree";
	const auto bad_leaf = bad_root / "sub" / "leaf";
	ok &= Expect(
	    CreateSecureDirectoryTree(bad_root, "Bad directory", 0750, 0700, geteuid(), create_boundary)
	        .ok,
	    "create tree root for insecure component cases");
	fs::create_directory_symlink(real_dir, bad_root / "sub", ec);
	ok &= Expect(!ec, "replace intermediate component with symlink");
	ok &= Expect(!CreateSecureDirectoryTree(bad_leaf, "Bad directory", 0750, 0700, geteuid(),
	                                        create_boundary)
	                  .ok,
	             "CreateSecureDirectoryTree rejects existing symlink component");
	ok &= Expect(!fs::exists(real_dir / "leaf"), "symlinked component is not populated");

	ok &= Expect(chmod((create_root / "sub").c_str(), 0777) == 0, "make intermediate insecure");
	ok &= Expect(!CreateSecureDirectoryTree(create_leaf, "Bad directory", 0750, 0700, geteuid(),
	                                        create_boundary)
	                  .ok,
	             "CreateSecureDirectoryTree rejects insecure existing intermediate");
	ok &= Expect(chmod((create_root / "sub").c_str(), 0700) == 0, "restore intermediate");
	ok &= Expect(chmod(create_leaf.c_str(), 0777) == 0, "make leaf insecure");
	ok &= Expect(!CreateSecureDirectoryTree(create_leaf, "Bad directory", 0750, 0700, geteuid(),
	                                        create_boundary)
	                  .ok,
	             "CreateSecureDirectoryTree rejects insecure existing leaf");
	ok &= Expect(chmod(create_leaf.c_str(), 0750) == 0, "restore leaf");

	const auto relative_create = CreateSecureDirectoryTree("relative/tree", "Relative directory",
	                                                       0750, 0700, geteuid(), create_boundary);
	ok &= Expect(!relative_create.ok && relative_create.error_code == 0 &&
	                 relative_create.error_message ==
	                     "Relative directory must be absolute: relative/tree",
	             "CreateSecureDirectoryTree rejects relative target");

	const auto outside_result = howdy::native::CreateSecureDirectoryTree(
	    "/tmp/outside-tree", "Outside directory", 0750, 0700, geteuid(), create_boundary);
	ok &= Expect(!outside_result.ok, "CreateSecureDirectoryTree rejects target outside boundary");

	const auto link_root = temp_root / "link-root";
	fs::create_directory_symlink(create_root, link_root, ec);
	const auto link_result = howdy::native::CreateSecureDirectoryTree(
	    link_root / "x", "Link directory", 0750, 0700, geteuid(),
	    howdy::native::file_security_internal::ValidationRoot{link_root});
	ok &= Expect(!ec && !link_result.ok, "CreateSecureDirectoryTree rejects symlink boundary root");

	const auto missing_root        = temp_root / "missing-boundary-root";
	const auto missing_root_result = howdy::native::CreateSecureDirectoryTree(
	    missing_root / "child", "Missing root directory", 0750, 0700, geteuid(),
	    howdy::native::file_security_internal::ValidationRoot{missing_root});
	ok &= Expect(!missing_root_result.ok && missing_root_result.error_code == ENOENT,
	             "CreateSecureDirectoryTree preserves ENOENT when boundary root cannot be opened");

	fs::remove_all(temp_root, ec);

	return ok ? 0 : 1;
}
