#include "auth_helper_test/auth_helper_test_groups.hpp"
#include "base/absolute_path.hpp"
#include "base/bit_flags.hpp"
#include "base/user_names.hpp"
#include "config_file/secure_config_open.hpp"
#include "config_file_testing/open_hooks.hpp"
#include "protocol/runtime_descriptor_message.hpp"
#include "runtime_descriptors/runtime_descriptors.hpp"
#include "storage_readiness/user_model_location.hpp"
#include "test_support.hpp"
#include "validated_test_values.hpp"

#include <array>
#include <cstdio>
#include <filesystem>
#include <string>
#include <system_error>

#include <fcntl.h>
#include <unistd.h>

#include <sys/stat.h>
#include <sys/types.h>

namespace {

	namespace fs = std::filesystem;
	using howdy::native::runtime_descriptor_message::ModelState;
	using howdy::native::runtime_descriptors::OpenedRuntimeDescriptors;
	using howdy::native::runtime_descriptors::OpenRuntimeDescriptors;
	using howdy::native::runtime_descriptors::RuntimeDescriptorSources;
	using howdy::test::Expect;
	using howdy::test::WriteFile;

	// Whether `fd` is a read-only, close-on-exec descriptor for the file at `path`.
	auto NamesFile(int fd, const fs::path &path) -> bool {
		struct stat opened{};
		struct stat named{};
		const int   flags      = fcntl(fd, F_GETFL);
		const int   descriptor = fcntl(fd, F_GETFD);
		return flags >= 0 &&
		       howdy::native::MaskedBits(flags, O_ACCMODE) ==
		           howdy::native::BitRepresentation(O_RDONLY) &&
		       descriptor >= 0 && howdy::native::HasAnyBits(descriptor, FD_CLOEXEC) &&
		       fstat(fd, &opened) == 0 && stat(path.c_str(), &named) == 0 &&
		       opened.st_dev == named.st_dev && opened.st_ino == named.st_ino;
	}

	auto ExpectConfigReopenRetryLoop(const fs::path &root, const RuntimeDescriptorSources &sources)
	    -> bool {
		struct ReopenCase {
			const char *label;
			int         replacements;
			bool        replacement_insecure;
			bool        expect_ok;
			int         expected_attempts;
		};

		const auto reopen_cases = std::to_array<ReopenCase>({
		    {
		        .label                = "recovers after single config replacement",
		        .replacements         = 1,
		        .replacement_insecure = false,
		        .expect_ok            = true,
		        .expected_attempts    = 2,
		    },
		    {
		        .label                = "recovers at kMaxConfigReopens boundary",
		        .replacements         = howdy::native::kMaxConfigReopens,
		        .replacement_insecure = false,
		        .expect_ok            = true,
		        .expected_attempts    = howdy::native::kMaxConfigReopens + 1,
		    },
		    {
		        .label                = "fails closed after kMaxConfigReopens exhaustion",
		        .replacements         = howdy::native::kMaxConfigReopens + 2,
		        .replacement_insecure = false,
		        .expect_ok            = false,
		        .expected_attempts    = howdy::native::kMaxConfigReopens + 1,
		    },
		    {
		        .label                = "stops retrying when replacement config is insecure",
		        .replacements         = 1,
		        .replacement_insecure = true,
		        .expect_ok            = false,
		        .expected_attempts    = 2,
		    },
		});

		struct ReopenHookState {
			fs::path config_path;
			fs::path staging_path;
			int      remaining_replacements = 0;
			bool     replacement_insecure   = false;
			int      attempts               = 0;
			bool     hook_ok                = true;
		};

		bool ok = true;
		for (const auto &test_case : reopen_cases) {
			const auto retry_config = root / "retry-config.ini";
			const auto staging_file = root / "retry-config.next";
			ok &= Expect(WriteFile(retry_config, "[core]\ndisabled = false\n") &&
			                 chmod(retry_config.c_str(), 0644) == 0,
			             std::string("write baseline config for ") + test_case.label);
			ReopenHookState hook_state{
			    .config_path            = retry_config,
			    .staging_path           = staging_file,
			    .remaining_replacements = test_case.replacements,
			    .replacement_insecure   = test_case.replacement_insecure,
			};
			auto retry_sources   = sources;
			retry_sources.config = howdy::test::RequireAbsoluteTestPath(retry_config.native());
			const howdy::native::config_file_testing::ScopedHooks hooks([&hook_state] -> void {
				++hook_state.attempts;
				if (hook_state.remaining_replacements <= 0) {
					return;
				}
				--hook_state.remaining_replacements;
				const mode_t mode = hook_state.replacement_insecure ? 0666 : 0644;
				hook_state.hook_ok &=
				    WriteFile(hook_state.staging_path, "[core]\ndisabled = false\n") &&
				    chmod(hook_state.staging_path.c_str(), mode) == 0 &&
				    std::rename(hook_state.staging_path.c_str(), hook_state.config_path.c_str()) ==
				        0;
			});

			const auto opened =
			    OpenRuntimeDescriptors(howdy::native::ModelUserName::Parse("alice"), retry_sources);
			ok &= Expect(hook_state.hook_ok,
			             std::string("replacement hook succeeded for ") + test_case.label);
			ok &= Expect(hook_state.attempts == test_case.expected_attempts,
			             std::string("attempt count matches for ") + test_case.label);
			if (test_case.expect_ok) {
				ok &= Expect(opened.ok && opened.config &&
				                 NamesFile(opened.config->Descriptor().Get(), retry_config),
				             std::string("opener ") + test_case.label);
			} else {
				ok &= Expect(!opened.ok && !opened.config.has_value() &&
				                 !opened.error_message.empty(),
				             std::string("opener ") + test_case.label);
			}
		}
		return ok;
	}

}  // namespace

auto RunAuthHelperDescriptorTests(const fs::path &temp_root) -> bool {
	bool            ok   = true;
	const auto      root = temp_root / "descriptors";
	std::error_code ec;
	if (!Expect(fs::create_directories(root / "models", ec) && chmod(root.c_str(), 0755) == 0 &&
	                chmod((root / "models").c_str(), 0755) == 0,
	            "create descriptor opener fixture")) {
		return false;
	}
	const auto config = root / "config.ini";
	const auto model  = root / "models" / "alice.dat";
	ok &=
	    Expect(WriteFile(config, "[core]\ndisabled = false\n") && chmod(config.c_str(), 0644) == 0,
		       "write descriptor opener config");
	ok &= Expect(WriteFile(model, "[]") && chmod(model.c_str(), 0600) == 0,
	             "write descriptor opener model");

	const RuntimeDescriptorSources sources{
	    .config                 = howdy::native::AbsolutePath::Parse(config.native()),
	    .user_models            = howdy::native::UserModelLocation({
	        .models_dir      = howdy::test::RequireAbsoluteTestPath((root / "models").native()),
	        .owner_uid       = geteuid(),
	        .validation_root = {.path = root},
	    }),
	    .config_owner_uid       = geteuid(),
	    .config_validation_root = {.path = root},
	};
	const auto open_for = [&](const std::string &user) -> OpenedRuntimeDescriptors {
		return OpenRuntimeDescriptors(howdy::native::ModelUserName::Parse(user), sources);
	};

	{
		const auto opened = open_for("alice");
		ok &= Expect(opened.ok && opened.model_state == ModelState::kReady &&
		                 opened.model_message.empty(),
		             "opener reports a ready model");
		ok &= Expect(opened.config && opened.model &&
		                 NamesFile(opened.config->Descriptor().Get(), config) &&
		                 NamesFile(opened.model->Descriptor().Get(), model),
		             "opener descriptors are read-only, close-on-exec and name the files");
	}
	{
		const auto opened = open_for("bob");
		ok &=
		    Expect(opened.ok && opened.model_state == ModelState::kMissing &&
			           !opened.model.has_value() && opened.config && opened.model_message.empty() &&
			           NamesFile(opened.config->Descriptor().Get(), config),
			       "opener reports a missing model and still opens the config");
	}
	{
		const auto opened = open_for("../alice");
		ok &= Expect(opened.ok && opened.model_state == ModelState::kInvalidUser &&
		                 !opened.model.has_value() && !opened.model_message.empty(),
		             "opener reports an invalid user name");
	}

	ok &= Expect(chmod(model.c_str(), 0666) == 0, "make opener model world-writable");
	{
		const auto opened = open_for("alice");
		ok &= Expect(opened.ok && opened.model_state == ModelState::kInvalidStorage &&
		                 !opened.model.has_value() && !opened.model_message.empty(),
		             "opener rejects a writable model");
	}
	ok &= Expect(chmod(model.c_str(), 0600) == 0, "restore opener model mode");

	const auto link_path = root / "models" / "alice-link.dat";
	ok &= Expect(link(model.c_str(), link_path.c_str()) == 0, "hard-link opener model");
	{
		const auto opened = open_for("alice");
		ok &= Expect(opened.ok && opened.model_state == ModelState::kInvalidStorage &&
		                 !opened.model.has_value(),
		             "opener rejects a hard-linked model");
	}
	ok &= Expect(unlink(link_path.c_str()) == 0, "remove opener model hard link");

	// No writer produces an empty model; one is left over, for example by an older version.
	const auto stranded = root / "models" / "carol.dat";
	ok &= Expect(WriteFile(stranded, "") && chmod(stranded.c_str(), 0600) == 0,
	             "create an empty model, as an older version could leave behind");
	{
		const auto opened = open_for("carol");
		ok &= Expect(opened.ok && opened.model_state == ModelState::kInvalidStorage &&
		                 !opened.model.has_value() && opened.model_message.contains("empty") &&
		                 opened.model_message.contains(stranded.string()),
		             "opener reports an empty model as invalid storage, by name");
	}

	{
		auto other_model_owner        = sources;
		other_model_owner.user_models = howdy::native::UserModelLocation({
		    .models_dir      = howdy::test::RequireAbsoluteTestPath((root / "models").native()),
		    .owner_uid       = static_cast<uid_t>(geteuid() + 1),
		    .validation_root = {.path = root},
		});
		const auto opened =
		    OpenRuntimeDescriptors(howdy::native::ModelUserName::Parse("alice"), other_model_owner);
		ok &= Expect(opened.ok && opened.model_state == ModelState::kInvalidStorage &&
		                 !opened.model.has_value() && opened.model_message.contains("owned by UID"),
		             "opener rejects a model with another owner");
	}

	fs::remove_all(root / "models", ec);
	ok &= Expect(!ec, "remove model directory before missing-directory check");
	{
		const auto opened = open_for("alice");
		ok &= Expect(opened.ok && opened.model_state == ModelState::kMissing,
		             "opener reports a missing model directory as a missing model");
	}

	{
		auto other_owner             = sources;
		other_owner.config_owner_uid = geteuid() + 1;
		const auto opened =
		    OpenRuntimeDescriptors(howdy::native::ModelUserName::Parse("alice"), other_owner);
		ok &= Expect(!opened.ok && !opened.config.has_value() &&
		                 opened.error_message.contains("owned by UID"),
		             "opener rejects a config with another owner");
	}
	ok &= Expect(chmod(config.c_str(), 0666) == 0, "make opener config world-writable");
	{
		const auto opened = open_for("alice");
		ok &= Expect(!opened.ok && !opened.config.has_value() && !opened.error_message.empty(),
		             "opener rejects a writable config");
	}
	ok &= Expect(chmod(config.c_str(), 0644) == 0, "restore opener config mode");

	const auto linked_config = root / "linked.ini";
	ok &= Expect(symlink(config.c_str(), linked_config.c_str()) == 0, "symlink opener config");
	{
		auto symlinked   = sources;
		symlinked.config = howdy::native::AbsolutePath::Parse(linked_config.native());
		const auto opened =
		    OpenRuntimeDescriptors(howdy::native::ModelUserName::Parse("alice"), symlinked);
		ok &= Expect(!opened.ok && opened.error_message.contains(linked_config.string()),
		             "opener refuses to follow a symlinked config");
	}
	{
		auto missing   = sources;
		missing.config = howdy::native::AbsolutePath::Parse((root / "missing.ini").native());
		const auto opened =
		    OpenRuntimeDescriptors(howdy::native::ModelUserName::Parse("alice"), missing);
		ok &= Expect(!opened.ok && opened.error_message.contains("missing.ini"),
		             "opener reports a missing config");
	}
	{
		const auto fifo_config = root / "config.fifo";
		ok &= Expect(mkfifo(fifo_config.c_str(), 0644) == 0, "create FIFO config fixture");
		auto fifo_sources   = sources;
		fifo_sources.config = howdy::native::AbsolutePath::Parse(fifo_config.native());
		const auto opened =
		    OpenRuntimeDescriptors(howdy::native::ModelUserName::Parse("alice"), fifo_sources);
		ok &= Expect(!opened.ok && !opened.config.has_value() && !opened.error_message.empty(),
		             "opener rejects a FIFO config without blocking");
	}
	ok &= ExpectConfigReopenRetryLoop(root, sources);
	return ok;
}
