#include "base/bit_flags.hpp"
#include "base/path_component.hpp"
#include "support/atomic_files.hpp"
#include "support/fd_io.hpp"
#include "support/scoped_fd.hpp"
#include "test_support.hpp"

#include <array>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

#include <fcntl.h>
#include <stdlib.h>
#include <unistd.h>

#include <sys/stat.h>

namespace {

	using howdy::test::CountFilesWithPrefix;
	using howdy::test::Expect;
	using howdy::test::ReadFile;
	using howdy::test::TemporaryDirectory;
	using howdy::test::WriteFile;

	auto CommitIsDurable(howdy::native::AtomicFileCommitResult result) -> bool {
		return howdy::native::AtomicFileCommitIsDurable(result);
	}

	template <typename Value, typename Callback>
	void WithPresent(std::optional<Value> &value, Callback callback) {
		if (value.has_value()) {
			callback();
		}
	}

	auto ExpectNonEnoentLstatFailsClosed(const std::filesystem::path &temp_root) -> bool {
		namespace fs = std::filesystem;
		using howdy::native::StagedFileMetadataPolicy;
		using howdy::native::StagedFileParentPolicy;
		bool ok = true;

		// A leaf exceeding NAME_MAX fails lstat with ENAMETOOLONG while its parent exists and is
		// writable; PrepareStagedFile must fail closed without creating any staged temp file.
		const auto overlong_destination = temp_root / std::string(300U, 'a');
		for (const auto metadata_policy : {
		         StagedFileMetadataPolicy::kPreserveExisting,
		         StagedFileMetadataPolicy::kUseDefaultMode,
		     }) {
			for (const auto parent_policy :
			     {StagedFileParentPolicy::kCreate, StagedFileParentPolicy::kRequireExisting}) {
				const auto staged = howdy::native::PrepareStagedFile(
				    overlong_destination, ".howdy-lstat-fail-",
				    howdy::native::kDefaultAtomicFileMode, metadata_policy, parent_policy);
				ok &= Expect(!staged.has_value(),
				             "PrepareStagedFile rejects non-ENOENT lstat failure (ENAMETOOLONG)");
				ok &= Expect(CountFilesWithPrefix(temp_root, ".howdy-lstat-fail-") == 0,
				             "non-ENOENT lstat failure creates no staged file");
			}
		}
		ok &= Expect(howdy::native::WriteAtomicFile(overlong_destination, "content") ==
		                 howdy::native::AtomicFileCommitResult::kNotCommitted,
		             "WriteAtomicFile fails closed on non-ENOENT lstat failure");
		ok &= Expect(CountFilesWithPrefix(temp_root, ".howdy-atomic-") == 0,
		             "WriteAtomicFile creates no staged file on non-ENOENT lstat failure");

		// An unsearchable (0400) parent allows open(O_DIRECTORY) under kRequireExisting while
		// lstat(parent/leaf) fails with EACCES for non-root callers.
		if (geteuid() != 0) {
			const auto      unsearchable_parent = temp_root / "unsearchable-parent";
			std::error_code ec;
			fs::create_directory(unsearchable_parent, ec);
			ok &= Expect(!ec && chmod(unsearchable_parent.c_str(), 0400) == 0,
			             "prepare unsearchable parent directory");
			const auto staged = howdy::native::PrepareStagedFile(
			    unsearchable_parent / "target", ".howdy-eacces-",
			    howdy::native::kDefaultAtomicFileMode, StagedFileMetadataPolicy::kPreserveExisting,
			    StagedFileParentPolicy::kRequireExisting);
			ok &= Expect(!staged.has_value(),
			             "PrepareStagedFile rejects EACCES lstat failure under unsearchable dir");
			(void)chmod(unsearchable_parent.c_str(), 0700);
			ok &= Expect(CountFilesWithPrefix(unsearchable_parent, ".howdy-eacces-") == 0,
			             "EACCES lstat failure creates no staged file");
			fs::remove_all(unsearchable_parent, ec);
		}
		return ok;
	}

	class ScopedTmpdirEnv {
	public:
		explicit ScopedTmpdirEnv(std::string_view value) {
			if (const char *existing = std::getenv("TMPDIR"); existing != nullptr) {
				previous_ = existing;
			}
			(void)setenv("TMPDIR", std::string(value).c_str(), 1);
		}

		~ScopedTmpdirEnv() {
			if (previous_.has_value()) {
				(void)setenv("TMPDIR", previous_->c_str(), 1);
			} else {
				(void)unsetenv("TMPDIR");
			}
		}

		ScopedTmpdirEnv(const ScopedTmpdirEnv &)                     = delete;
		auto operator=(const ScopedTmpdirEnv &) -> ScopedTmpdirEnv & = delete;
		ScopedTmpdirEnv(ScopedTmpdirEnv &&)                          = delete;
		auto operator=(ScopedTmpdirEnv &&) -> ScopedTmpdirEnv &      = delete;

	private:
		std::optional<std::string> previous_;
	};

	auto ExpectTemporaryStagedFileTmpdirMatrix(const std::filesystem::path &temp_root) -> bool {
		namespace fs              = std::filesystem;
		bool            ok        = true;
		const auto      scratch   = temp_root / "scratch-tmpdir";
		const auto      child_dir = scratch / "child";
		std::error_code ec;
		fs::create_directories(child_dir, ec);
		ok &= Expect(!ec, "create scratch directory for TMPDIR matrix");
		const auto prefix = howdy::native::PathComponent::Parse("howdy-tmp-");
		ok &= Expect(prefix.has_value(), "parse valid temporary staged file prefix");
		if (!prefix.has_value()) {
			return false;
		}

		struct TmpdirCase {
			std::string      value;
			bool             expected_success;
			std::string_view label;
		};

		const auto cases = std::to_array<TmpdirCase>({
		    {.value = scratch.native(), .expected_success = true, .label = "canonical TMPDIR"},
		    {
		        .value            = scratch.native() + "/",
		        .expected_success = true,
		        .label            = "single trailing slash TMPDIR",
		    },
		    {
		        .value            = scratch.native() + "///",
		        .expected_success = true,
		        .label            = "multiple trailing slashes TMPDIR",
		    },
		    {.value = "relative-tmpdir", .expected_success = false, .label = "relative TMPDIR"},
		    {
		        .value            = scratch.native() + "/./child",
		        .expected_success = false,
		        .label            = "dot component TMPDIR",
		    },
		    {
		        .value            = child_dir.native() + "/..",
		        .expected_success = false,
		        .label            = "dot-dot component TMPDIR",
		    },
		    {
		        .value            = scratch.native() + "//child",
		        .expected_success = false,
		        .label            = "empty component TMPDIR",
		    },
		});

		for (const auto &entry : cases) {
			const ScopedTmpdirEnv env_guard(entry.value);
			auto staged = howdy::native::CreateTemporaryStagedFile(*prefix, std::nullopt);
			ok &= Expect(staged.has_value() == entry.expected_success,
			             std::string("CreateTemporaryStagedFile handles ") +
			                 std::string(entry.label));
			if (staged.has_value()) {
				ok &= Expect(staged->path.Path() == staged->staged.Path(),
				             "CreateTemporaryStagedFile returns matching AbsolutePath");
				staged->staged.Cleanup();
			}
		}
		ok &= Expect(CountFilesWithPrefix(scratch, "howdy-tmp-") == 0,
		             "TMPDIR matrix leaves no temporary staged files behind");
		return ok;
	}

	auto ExpectCallbackFailureMatrix(const std::filesystem::path &temp_root) -> bool {
		namespace fs = std::filesystem;
		using howdy::native::AtomicFileCommitIsDurable;
		using howdy::native::AtomicFileCommitResult;
		using howdy::native::AtomicFileInstallPolicy;
		using howdy::native::AtomicFileMayHaveCommitted;
		using howdy::native::AtomicRename;
		using howdy::native::AtomicRenameFn;
		using howdy::native::AtomicRenameMode;
		using howdy::native::AtomicRenameResult;
		using howdy::native::InstallStagedFile;
		using howdy::native::PrepareStagedFile;
		using howdy::native::RenamePaths;
		using howdy::native::SyncParentDirectory;
		using howdy::native::WriteAllToFd;

		bool            ok = true;
		std::error_code ec;

		// Null or empty atomic_rename callbacks under kNoReplaceExisting must clean up and report
		// kNotCommitted without throwing or dereferencing a null pointer.
		const auto check_empty_rename = [&](const std::string &name,
		                                    const auto        &rename_callback) -> void {
			const auto destination = temp_root / (name + "-dest");
			auto       staged      = PrepareStagedFile(destination, ".howdy-cb-");
			ok &= Expect(staged.has_value(), name + ": prepare staged file");
			WithPresent(staged, [&] -> void {
				const auto staged_path = staged->Path();
				ok &= Expect(WriteAllToFd(staged->Fd().Get(), "payload"),
				             name + ": write staged file");
				const auto result =
				    InstallStagedFile(*staged, destination, SyncParentDirectory,
					                  AtomicFileInstallPolicy::kNoReplaceExisting, rename_callback);
				ok &= Expect(result == AtomicFileCommitResult::kNotCommitted,
				             name + ": empty atomic_rename reports kNotCommitted");
				ok &= Expect(!AtomicFileMayHaveCommitted(result),
				             name + ": empty atomic_rename is not possibly committed");
				ok &=
				    Expect(!fs::exists(destination, ec) && !ec, name + ": destination not created");
				ok &= Expect(!fs::exists(staged_path, ec) && !ec && staged->Path().empty(),
				             name + ": staged file cleaned up");
			});
		};
		check_empty_rename("nullptr-rename", nullptr);
		check_empty_rename("null-fn-rename", AtomicRenameFn{nullptr});
		check_empty_rename(
		    "empty-function-rename",
		    std::function<AtomicRenameResult(const RenamePaths &, AtomicRenameMode)>{});

		// Empty atomic_rename under kReplaceExisting still succeeds via ReplacePath.
		{
			const auto destination = temp_root / "replace-with-null-rename";
			auto       staged      = PrepareStagedFile(destination, ".howdy-cb-");
			ok &= Expect(staged.has_value(), "replace with null rename: prepare");
			WithPresent(staged, [&] -> void {
				ok &= Expect(WriteAllToFd(staged->Fd().Get(), "replaced"),
				             "replace with null rename: write");
				const auto result =
				    InstallStagedFile(*staged, destination, SyncParentDirectory,
					                  AtomicFileInstallPolicy::kReplaceExisting, nullptr);
				ok &= Expect(result == AtomicFileCommitResult::kCommitted,
				             "replace with null rename commits durably");
				ok &= Expect(ReadFile(destination) == "replaced",
				             "replace with null rename installs content");
			});
		}

		// Throwing atomic_rename callbacks (before or after actual rename) must not escape:
		// CommitStagedFile reports kStateUncertain and cleans up any remaining staged path.
		struct ThrowingRenameCase {
			std::string_view label;
			bool             rename_before_throw;
		};

		const auto throwing_cases = std::to_array<ThrowingRenameCase>({
		    {.label = "throw-before-rename", .rename_before_throw = false},
		    {.label = "throw-after-rename", .rename_before_throw = true},
		});
		for (const auto &entry : throwing_cases) {
			const std::string tag(entry.label);
			const auto        destination = temp_root / (tag + "-dest");
			auto              staged      = PrepareStagedFile(destination, ".howdy-cb-");
			ok &= Expect(staged.has_value(), tag + ": prepare staged file");
			WithPresent(staged, [&] -> void {
				const auto staged_path = staged->Path();
				ok &= Expect(WriteAllToFd(staged->Fd().Get(), "payload"), tag + ": write staged");
				const auto throwing_rename = [rename_first = entry.rename_before_throw](
				                                 const RenamePaths &paths,
				                                 AtomicRenameMode   mode) -> AtomicRenameResult {
					if (rename_first) {
						(void)AtomicRename(paths, mode);
					}
					throw std::runtime_error("injected rename exception");
				};
				const auto result =
				    InstallStagedFile(*staged, destination, SyncParentDirectory,
					                  AtomicFileInstallPolicy::kNoReplaceExisting, throwing_rename);
				ok &= Expect(result == AtomicFileCommitResult::kStateUncertain,
				             tag + ": throwing atomic_rename reports kStateUncertain");
				ok &=
				    Expect(AtomicFileMayHaveCommitted(result) && !AtomicFileCommitIsDurable(result),
					       tag + ": throwing atomic_rename is possibly committed, not durable");
				ok &= Expect(!fs::exists(staged_path, ec) && !ec && staged->Path().empty(),
				             tag + ": staged path is absent and cleared");
				if (entry.rename_before_throw) {
					ok &= Expect(ReadFile(destination) == "payload",
					             tag + ": destination keeps renamed content");
				} else {
					ok &= Expect(!fs::exists(destination, ec) && !ec,
					             tag + ": destination absent when throw preceded rename");
				}
			});
		}

		// A throwing sync_parent callback after rename must report kCommittedSyncFailed.
		{
			const auto destination = temp_root / "throwing-sync-parent-dest";
			auto       staged      = PrepareStagedFile(destination, ".howdy-cb-");
			ok &= Expect(staged.has_value(), "throwing sync_parent: prepare");
			WithPresent(staged, [&] -> void {
				const auto staged_path = staged->Path();
				ok &= Expect(WriteAllToFd(staged->Fd().Get(), "synced-throw"),
				             "throwing sync_parent: write");
				const auto throwing_sync = [](const fs::path &) -> bool {
					throw std::runtime_error("injected sync exception");
				};
				const auto result = InstallStagedFile(*staged, destination, throwing_sync);
				ok &= Expect(result == AtomicFileCommitResult::kCommittedSyncFailed,
				             "throwing sync_parent reports kCommittedSyncFailed");
				ok &= Expect(ReadFile(destination) == "synced-throw",
				             "throwing sync_parent preserves committed destination");
				ok &= Expect(!fs::exists(staged_path, ec) && !ec && staged->Path().empty(),
				             "throwing sync_parent disarms staged path");
			});
		}

		// Direct CommitStagedFile with empty CommitOperations handles both policies safely.
		for (const auto policy : {
		         AtomicFileInstallPolicy::kNoReplaceExisting,
		         AtomicFileInstallPolicy::kReplaceExisting,
		     }) {
			const std::string tag         = policy == AtomicFileInstallPolicy::kNoReplaceExisting
			                                    ? "direct-empty-noreplace"
			                                    : "direct-empty-replace";
			const auto        destination = temp_root / (tag + "-dest");
			auto              staged      = PrepareStagedFile(destination, ".howdy-cb-");
			ok &= Expect(staged.has_value(), tag + ": prepare");
			WithPresent(staged, [&] -> void {
				const auto staged_path = staged->Path();
				ok &= Expect(WriteAllToFd(staged->Fd().Get(), "direct"), tag + ": write");
				const auto result = howdy::native::atomic_files_detail::CommitStagedFile(
				    *staged, destination, policy, {});
				const auto expected = policy == AtomicFileInstallPolicy::kNoReplaceExisting
				                          ? AtomicFileCommitResult::kNotCommitted
				                          : AtomicFileCommitResult::kCommittedSyncFailed;
				ok &= Expect(result == expected, tag + ": reports expected commit result");
				ok &= Expect(!fs::exists(staged_path, ec) && !ec && staged->Path().empty(),
				             tag + ": staged path cleared");
			});
		}

		return ok;
	}

}  // namespace

auto main() -> int {
	namespace fs              = std::filesystem;
	bool            ok        = true;
	const auto      temp_root = fs::current_path() / "howdy-atomic-files-test";
	std::error_code ec;
	fs::remove_all(temp_root, ec);
	ec.clear();
	fs::create_directories(temp_root, ec);
	ok &= Expect(!ec, "create atomic files test root");
	ec.clear();
	const TemporaryDirectory temp_guard(temp_root);

	howdy::native::StagedFile empty_path_install(
	    howdy::native::ScopedFd(open("/dev/null", O_WRONLY | O_CLOEXEC)), {});
	ok &= Expect(empty_path_install.Fd().Get() >= 0, "open fd for empty-path staged install");
	ok &= Expect(!CommitIsDurable(
	                 howdy::native::InstallStagedFile(empty_path_install, temp_root / "unused")),
	             "staged install rejects empty path");
	ok &= Expect(empty_path_install.Fd().Get() < 0, "empty-path staged install closes fd");

	const auto blocked_parent = temp_root / "blocked-parent";
	ok &= Expect(WriteFile(blocked_parent, "not a directory"),
	             "create file blocking staged parent directory");
	ok &= Expect(!howdy::native::PrepareStagedFile(blocked_parent / "models" / "model.onnx",
	                                               ".howdy-download-")
	                  .has_value(),
	             "prepare staged file returns nullopt when parent creation fails");
	ok &= Expect(!howdy::native::SyncParentDirectory(blocked_parent / "model.onnx"),
	             "parent-directory sync reports open failure");

	const auto require_existing_parent      = temp_root / "require-existing-parent";
	const auto require_existing_destination = require_existing_parent / "model.onnx";
	fs::create_directory(require_existing_parent, ec);
	ok &= Expect(!ec, "create existing parent for require-existing policy");
	auto require_existing_staged =
	    howdy::native::PrepareStagedFile(require_existing_destination, ".howdy-require-existing-",
		                                 howdy::native::kDefaultAtomicFileMode,
		                                 howdy::native::StagedFileMetadataPolicy::kPreserveExisting,
		                                 howdy::native::StagedFileParentPolicy::kRequireExisting);
	ok &= Expect(require_existing_staged.has_value(),
	             "require-existing policy accepts existing real parent");
	WithPresent(require_existing_staged, [&] -> void {
		ok &= Expect(fs::exists(require_existing_staged->Path(), ec) && !ec,
		             "require-existing policy creates staged file in real parent");
		require_existing_staged->Cleanup();
	});
	fs::remove_all(require_existing_parent, ec);
	ec.clear();

	const auto missing_require_existing_parent = temp_root / "missing-require-existing-parent";
	const auto missing_require_existing_destination =
	    missing_require_existing_parent / "model.onnx";
	fs::remove_all(missing_require_existing_parent, ec);
	ec.clear();
	auto const missing_require_existing_staged = howdy::native::PrepareStagedFile(
	    missing_require_existing_destination, ".howdy-require-existing-",
	    howdy::native::kDefaultAtomicFileMode,
	    howdy::native::StagedFileMetadataPolicy::kPreserveExisting,
	    howdy::native::StagedFileParentPolicy::kRequireExisting);
	ok &= Expect(!missing_require_existing_staged.has_value(),
	             "require-existing policy rejects missing parent");
	ok &= Expect(!fs::exists(missing_require_existing_parent, ec) && !ec,
	             "require-existing policy does not create missing parent");

	const auto symlink_target      = temp_root / "require-existing-symlink-target";
	const auto symlink_parent      = temp_root / "require-existing-symlink-parent";
	const auto symlink_destination = symlink_parent / "model.onnx";
	fs::remove_all(symlink_target, ec);
	fs::remove(symlink_parent, ec);
	ec.clear();
	fs::create_directory(symlink_target, ec);
	ok &= Expect(!ec, "create require-existing symlink target");
	const bool symlink_created = symlink(symlink_target.c_str(), symlink_parent.c_str()) == 0;
	ok &= Expect(symlink_created, "create require-existing symlink parent");
	if (symlink_created) {
		auto const symlink_staged = howdy::native::PrepareStagedFile(
		    symlink_destination, ".howdy-require-existing-", howdy::native::kDefaultAtomicFileMode,
		    howdy::native::StagedFileMetadataPolicy::kPreserveExisting,
		    howdy::native::StagedFileParentPolicy::kRequireExisting);
		ok &= Expect(!symlink_staged.has_value(), "require-existing policy rejects symlink parent");
		ok &= Expect(CountFilesWithPrefix(symlink_target, ".howdy-require-existing-") == 0,
		             "require-existing policy creates no staged file through symlink");
	}
	fs::remove(symlink_parent, ec);
	fs::remove_all(symlink_target, ec);
	ec.clear();

	const auto successful_install_destination = temp_root / "successful-install.onnx";
	auto       successful_install =
	    howdy::native::PrepareStagedFile(successful_install_destination, ".howdy-download-");
	ok &= Expect(successful_install.has_value(), "prepare staged file for successful install");
	WithPresent(successful_install, [&] -> void {
		const auto staged_path = successful_install->Path();
		ok &= Expect(howdy::native::WriteAllToFd(successful_install->Fd().Get(), "model"),
		             "download-like write leaves staged fd open before install");
		ok &= Expect(successful_install->Fd().Get() >= 0,
		             "download-like staged fd remains open until install");
		ok &= Expect(CommitIsDurable(howdy::native::InstallStagedFile(
		                 *successful_install, successful_install_destination)),
		             "install staged file fsyncs and closes download-like open fd");
		ok &= Expect(successful_install->Fd().Get() < 0, "successful install closes staged fd");
		ok &= Expect(successful_install->Path().empty(), "successful install clears staged path");
		ok &= Expect(fs::exists(successful_install_destination, ec) && !ec,
		             "successful install creates destination");
		ok &= Expect(ReadFile(successful_install_destination) == "model",
		             "successful install preserves staged content");
		ok &= Expect(!fs::exists(staged_path, ec) && !ec,
		             "successful install removes staged temp path");
	});

	const auto uncertain_install_destination = temp_root / "uncertain-install.onnx";
	auto       uncertain_install =
	    howdy::native::PrepareStagedFile(uncertain_install_destination, ".howdy-download-");
	ok &= Expect(uncertain_install.has_value(), "prepare staged file for uncertain install");
	WithPresent(uncertain_install, [&] -> void {
		ok &= Expect(howdy::native::WriteAllToFd(uncertain_install->Fd().Get(), "model"),
		             "write uncertain staged install content");
		const auto install_result = howdy::native::InstallStagedFile(
		    *uncertain_install, uncertain_install_destination, howdy::test::FailParentSync);
		ok &= Expect(install_result == howdy::native::AtomicFileCommitResult::kCommittedSyncFailed,
		             "failed parent sync reports committed install with uncertain durability");
		ok &= Expect(ReadFile(uncertain_install_destination) == "model",
		             "failed parent sync leaves committed destination visible");
		ok &= Expect(uncertain_install->Path().empty(),
		             "failed parent sync clears consumed staged path");
	});

	// A null or empty parent sync skips the sync: the install commits with uncertain durability.
	const auto skip_sync = [&](const std::string &name, const auto &sync_parent) -> void {
		const auto destination = temp_root / (name + "-install.onnx");
		auto       staged      = howdy::native::PrepareStagedFile(destination, ".howdy-download-");
		ok &= Expect(staged.has_value(), name + ": prepare staged file");
		WithPresent(staged, [&] -> void {
			ok &= Expect(howdy::native::WriteAllToFd(staged->Fd().Get(), "model"),
			             name + ": write staged content");
			ok &= Expect(howdy::native::InstallStagedFile(*staged, destination, sync_parent) ==
			                 howdy::native::AtomicFileCommitResult::kCommittedSyncFailed,
			             name + ": skipped sync reports uncertain durability");
			ok &= Expect(ReadFile(destination) == "model", name + ": install still commits");
		});
	};
	skip_sync("nullptr-sync", nullptr);
	skip_sync("null-pointer-sync", howdy::native::SyncParentDirectoryFn{nullptr});
	skip_sync("empty-function-sync", std::function<bool(const std::filesystem::path &)>{});

	const auto failed_install_destination = temp_root / "failed-install.onnx";
	auto       failed_install =
	    howdy::native::PrepareStagedFile(failed_install_destination, ".howdy-download-");
	ok &= Expect(failed_install.has_value(), "prepare staged file for failed install");
	WithPresent(failed_install, [&] -> void {
		const auto staged_path = failed_install->Path();
		ok &= Expect(!CommitIsDurable(howdy::native::InstallStagedFile(
		                 *failed_install, temp_root / "missing" / "model")),
		             "staged install fails for missing destination parent");
		ok &= Expect(!fs::exists(staged_path, ec) && !ec,
		             "failed staged install removes staged file");
	});

	const auto atomic_new_path = temp_root / "atomic" / "new-file";
	ok &= Expect(CommitIsDurable(howdy::native::WriteAtomicFile(atomic_new_path, "new content",
	                                                            S_IRUSR | S_IWUSR)),
	             "atomic writer creates new file");
	ok &= Expect(ReadFile(atomic_new_path) == "new content", "atomic writer preserves new content");
	struct stat atomic_new_stat{};
	ok &=
	    Expect(stat(atomic_new_path.c_str(), &atomic_new_stat) == 0, "stat atomic writer new file");
	ok &= Expect(S_ISREG(atomic_new_stat.st_mode), "atomic writer new target is regular file");
	ok &= Expect(howdy::native::MaskedBits(atomic_new_stat.st_mode, 07777) == 0600,
	             "atomic writer applies requested new-file mode");
	ok &= Expect(CountFilesWithPrefix(atomic_new_path.parent_path(), ".howdy-atomic-") == 0,
	             "atomic writer removes staged file after new-file install");

	const auto atomic_existing_path = temp_root / "atomic-existing";
	ok &=
	    Expect(WriteFile(atomic_existing_path, "initial"), "create existing atomic writer target");
	ok &= Expect(chmod(atomic_existing_path.c_str(), 0640) == 0,
	             "set existing atomic writer target mode");
	ok &= Expect(
	    CommitIsDurable(howdy::native::WriteAtomicFile(atomic_existing_path, "replacement", 0600)),
	    "atomic writer replaces existing file");
	ok &= Expect(ReadFile(atomic_existing_path) == "replacement",
	             "atomic writer preserves replacement content");
	struct stat atomic_existing_stat{};
	ok &= Expect(stat(atomic_existing_path.c_str(), &atomic_existing_stat) == 0,
	             "stat replaced atomic writer file");
	ok &= Expect(howdy::native::MaskedBits(atomic_existing_stat.st_mode, 07777) == 0640,
	             "atomic writer preserves existing-file mode");
	ok &= Expect(CountFilesWithPrefix(atomic_existing_path.parent_path(), ".howdy-atomic-") == 0,
	             "atomic writer removes staged file after replacement");

	const auto no_replace_path = temp_root / "atomic-no-replace";
	ok &= Expect(WriteFile(no_replace_path, "initial"), "create no-replace atomic writer target");
	auto no_replace_staged =
	    howdy::native::PrepareStagedFile(no_replace_path, ".howdy-no-replace-");
	ok &= Expect(no_replace_staged.has_value(), "prepare no-replace staged file");
	WithPresent(no_replace_staged, [&] -> void {
		const auto staged_path = no_replace_staged->Path();
		ok &= Expect(howdy::native::WriteAllToFd(no_replace_staged->Fd().Get(), "replacement"),
		             "write no-replace staged file");
		const auto result = howdy::native::InstallStagedFile(
		    *no_replace_staged, no_replace_path, howdy::native::SyncParentDirectory,
		    howdy::native::AtomicFileInstallPolicy::kNoReplaceExisting);
		ok &= Expect(result == howdy::native::AtomicFileCommitResult::kDestinationExists,
		             "no-replace install reports existing destination");
		ok &= Expect(!howdy::native::AtomicFileMayHaveCommitted(result),
		             "no-replace collision is not possibly committed");
		ok &= Expect(ReadFile(no_replace_path) == "initial",
		             "no-replace install preserves existing content");
		ok &=
		    Expect(!fs::exists(staged_path, ec) && !ec, "no-replace collision removes staged file");
	});

	const auto default_mode_path = temp_root / "default-mode-existing";
	ok &= Expect(WriteFile(default_mode_path, "old"), "create default-mode policy target");
	ok &=
	    Expect(chmod(default_mode_path.c_str(), 0600) == 0, "set default-mode policy target mode");
	auto default_mode_staged = howdy::native::PrepareStagedFile(
	    default_mode_path, ".howdy-default-mode-", S_IRUSR | S_IWUSR | S_IRGRP,
	    howdy::native::StagedFileMetadataPolicy::kUseDefaultMode);
	ok &= Expect(default_mode_staged.has_value(), "prepare default-mode policy staged file");
	WithPresent(default_mode_staged, [&] -> void {
		ok &= Expect(howdy::native::WriteAllToFd(default_mode_staged->Fd().Get(), "new"),
		             "write default-mode policy staged file");
		ok &= Expect(CommitIsDurable(
		                 howdy::native::InstallStagedFile(*default_mode_staged, default_mode_path)),
		             "install default-mode policy staged file");
		ok &= Expect(ReadFile(default_mode_path) == "new",
		             "default-mode policy installs replacement content");
		struct stat default_mode_stat{};
		ok &= Expect(stat(default_mode_path.c_str(), &default_mode_stat) == 0,
		             "stat default-mode policy target");
		ok &= Expect(howdy::native::MaskedBits(default_mode_stat.st_mode, 07777) == 0640,
		             "default-mode policy applies requested mode to existing file");
		ok &= Expect(
		    CountFilesWithPrefix(default_mode_path.parent_path(), ".howdy-default-mode-") == 0,
		    "default-mode policy removes staged file after replacement");
	});

	const auto atomic_directory_target = temp_root / "atomic-directory-target";
	fs::create_directory(atomic_directory_target, ec);
	ok &= Expect(!ec, "create directory atomic writer target");
	ok &= Expect(!CommitIsDurable(
	                 howdy::native::WriteAtomicFile(atomic_directory_target, "must not replace")),
	             "atomic writer rejects directory target");
	ok &= Expect(fs::is_directory(atomic_directory_target, ec) && !ec,
	             "atomic writer leaves directory target unchanged");
	ok &= Expect(CountFilesWithPrefix(atomic_directory_target.parent_path(), ".howdy-atomic-") == 0,
	             "atomic writer creates no staged file for directory target");

	const auto atomic_link_real = temp_root / "atomic-link-real";
	const auto atomic_link      = temp_root / "atomic-link";
	ok &= Expect(WriteFile(atomic_link_real, "real content"), "create symlink target file");
	fs::create_symlink(atomic_link_real, atomic_link, ec);
	ok &= Expect(!ec, "create symlink atomic writer destination");
	ok &= Expect(!CommitIsDurable(howdy::native::WriteAtomicFile(atomic_link, "must not write")),
	             "atomic writer rejects symlink destination");
	ok &= Expect(fs::is_symlink(atomic_link, ec) && !ec &&
	                 ReadFile(atomic_link_real) == "real content",
	             "atomic writer leaves symlink and its target unchanged");

	const auto atomic_dangling = temp_root / "atomic-dangling-link";
	fs::create_symlink(temp_root / "atomic-missing-target", atomic_dangling, ec);
	ok &= Expect(!ec, "create dangling symlink atomic writer destination");
	ok &=
	    Expect(!CommitIsDurable(howdy::native::WriteAtomicFile(atomic_dangling, "must not write")),
		       "atomic writer rejects dangling symlink destination");
	ok &= Expect(fs::is_symlink(atomic_dangling, ec) && !ec &&
	                 !fs::exists(temp_root / "atomic-missing-target", ec),
	             "atomic writer leaves dangling symlink unchanged");

	const auto atomic_blocked_parent = temp_root / "atomic-blocked-parent";
	ok &= Expect(WriteFile(atomic_blocked_parent, "blocking content"),
	             "create file blocking atomic writer parent");
	const auto atomic_blocked_path = atomic_blocked_parent / "child" / "file";
	ok &= Expect(
	    !CommitIsDurable(howdy::native::WriteAtomicFile(atomic_blocked_path, "must not write")),
	    "atomic writer rejects blocked parent path");
	ok &= Expect(!fs::exists(atomic_blocked_parent / "child", ec) && !ec,
	             "atomic writer creates no child under blocked parent");
	ok &= Expect(ReadFile(atomic_blocked_parent) == "blocking content",
	             "atomic writer preserves blocking file content");

	const auto atomic_write_failure_path = temp_root / "atomic-write-failure";
	ok &= Expect(WriteFile(atomic_write_failure_path, "original content"),
	             "create atomic writer write-failure target");
	howdy::test::FileSizeLimitGuard file_size_limit_guard;
	ok &= Expect(file_size_limit_guard.Ready(), "prepare file-size limit for failed atomic write");
	bool atomic_write_failed = false;
	if (file_size_limit_guard.Ready()) {
		const bool limited_file_size = file_size_limit_guard.SetZero();
		ok &= Expect(limited_file_size, "limit file size for failed atomic write");
		if (limited_file_size) {
			atomic_write_failed = !CommitIsDurable(
			    howdy::native::WriteAtomicFile(atomic_write_failure_path, "replacement"));
			ok &= Expect(file_size_limit_guard.Restore(), "restore file-size resource limit");
		}
	}
	ok &= Expect(atomic_write_failed, "atomic writer reports staged content write failure");
	ok &= Expect(ReadFile(atomic_write_failure_path) == "original content",
	             "failed atomic write preserves existing target");
	ok &=
	    Expect(CountFilesWithPrefix(atomic_write_failure_path.parent_path(), ".howdy-atomic-") == 0,
		       "failed atomic write removes staged file");
	ok &= ExpectNonEnoentLstatFailsClosed(temp_root);
	ok &= ExpectTemporaryStagedFileTmpdirMatrix(temp_root);
	ok &= ExpectCallbackFailureMatrix(temp_root);
	return ok ? 0 : 1;
}
