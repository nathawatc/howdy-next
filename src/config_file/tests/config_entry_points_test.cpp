#include "auth_helper/runtime_descriptors.hpp"
#include "config/runtime_config_loader.hpp"
#include "config_file_testing/open_hooks.hpp"
#include "storage/user_model_location.hpp"
#include "test_support.hpp"

#include <array>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <system_error>

#include <unistd.h>

#include <sys/stat.h>
#include <sys/types.h>

namespace {

	namespace fs = std::filesystem;
	using howdy::test::Expect;
	using howdy::test::WriteFile;

	constexpr std::string_view kConfig = "[core]\ndisabled = false\n";

	// One malformed config tree. `prepare` builds it under `root`; `replace` (optional) runs in
	// the window between open and check.
	struct ConfigCase {
		std::string_view                            label;
		std::function<bool(const fs::path &root)>   prepare;
		std::function<void(const fs::path &config)> replace;
		bool                                        accepted = false;
	};

	auto WriteConfig(const fs::path &path, mode_t mode) -> bool {
		return WriteFile(path, kConfig) && chmod(path.c_str(), mode) == 0;
	}

}  // namespace

// Every config reader goes through OpenSecureConfigForRead: the runtime loader the CLI and compare
// use, and the descriptor opener the setuid helper and a root PAM module use. Each malformed
// config must fail closed through both.
auto main() -> int {
	bool            ok = true;
	std::error_code ec;
	const auto      base = fs::current_path() / "config-entry-points-test";
	fs::remove_all(base, ec);

	const auto write_secure = [](const fs::path &root) -> bool {
		return WriteConfig(root / "config.ini", 0644);
	};
	const auto cases = std::to_array<ConfigCase>({
	    {
	        .label    = "a secure config",
	        .prepare  = write_secure,
	        .accepted = true,
	    },
	    {
	        .label   = "a missing config",
	        .prepare = [](const fs::path & /*root*/) -> bool {
		        return true;
	        },
	    },
	    {
	        .label   = "a world-writable config",
	        .prepare = [](const fs::path &root) -> bool {
		        return WriteConfig(root / "config.ini", 0666);
	        },
	    },
	    {
	        .label   = "a group-writable config",
	        .prepare = [](const fs::path &root) -> bool {
		        return WriteConfig(root / "config.ini", 0664);
	        },
	    },
	    {
	        .label   = "a symlinked config",
	        .prepare = [](const fs::path &root) -> bool {
		        std::error_code link_error;
		        fs::create_symlink(root / "real.ini", root / "config.ini", link_error);
		        return WriteConfig(root / "real.ini", 0644) && !link_error;
	        },
	    },
	    {
	        .label   = "a directory named config.ini",
	        .prepare = [](const fs::path &root) -> bool {
		        std::error_code directory_error;
		        return fs::create_directory(root / "config.ini", directory_error);
	        },
	    },
	    {
	        .label   = "a config replaced by an insecure one after the open",
	        .prepare = write_secure,
	        .replace = [](const fs::path &config) -> void {
		        const auto staging = config.parent_path() / "config.next";
		        (void)WriteConfig(staging, 0666);
		        (void)std::rename(staging.c_str(), config.c_str());
	        },
	    },
	});

	int index = 0;
	for (const auto &test_case : cases) {
		for (const bool through_descriptors : {false, true}) {
			const auto root = base / std::to_string(index++);
			fs::create_directories(root / "models", ec);
			ok &= Expect(!ec && chmod(root.c_str(), 0755) == 0 &&
			                 chmod((root / "models").c_str(), 0700) == 0 && test_case.prepare(root),
			             std::string("prepare ") + std::string(test_case.label));
			const auto config = root / "config.ini";
			// The hook replaces the config once, on the first open only.
			bool                                                  replaced = false;
			const howdy::native::config_file_testing::ScopedHooks hooks([&] -> void {
				if (test_case.replace && !replaced) {
					replaced = true;
					test_case.replace(config);
				}
			});

			bool accepted = false;
			if (through_descriptors) {
				const howdy::native::auth_helper::RuntimeDescriptorSources sources{
				    .config                 = config,
				    .user_models            = howdy::native::UserModelLocation({
				        .models_dir      = root / "models",
				        .owner_uid       = geteuid(),
				        .validation_root = {.path = root},
				    }),
				    .config_owner_uid       = geteuid(),
				    .config_validation_root = {.path = root},
				};
				accepted = howdy::native::auth_helper::OpenRuntimeDescriptors("alice", sources)
				               .config.Valid();
			} else {
				accepted = howdy::native::LoadRuntimeConfig(config, geteuid(), {.path = root}).ok;
			}
			ok &= Expect(
			    accepted == test_case.accepted,
			    std::string(through_descriptors ? "descriptor opener " : "runtime loader ") +
			        (test_case.accepted ? "accepts " : "rejects ") + std::string(test_case.label));
		}
	}
	fs::remove_all(base, ec);
	return ok ? 0 : 1;
}
