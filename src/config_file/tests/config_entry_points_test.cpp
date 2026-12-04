#include "base/absolute_path.hpp"
#include "base/user_names.hpp"
#include "config/runtime_config_loader.hpp"
#include "config_file/secure_config_open.hpp"
#include "config_file_testing/open_hooks.hpp"
#include "config_path_test_support.hpp"
#include "runtime_descriptors/runtime_descriptors.hpp"
#include "storage_readiness/user_model_location.hpp"
#include "test_support.hpp"
#include "validated_test_values.hpp"

#include <array>
#include <cstdint>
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

	enum class ConfigReader : std::uint8_t {
		kLoader,
		kRuntimeDescriptors,
		kVerifiedOpen,
	};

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
// config must fail closed through every opener.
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
	        .label   = "a hard-linked config",
	        .prepare = [](const fs::path &root) -> bool {
		        if (!WriteConfig(root / "config.ini", 0644)) {
			        return false;
		        }
		        fs::create_hard_link(root / "config.ini", root / "linked.ini");
		        return true;
	        },
	    },
	    {
	        .label   = "a FIFO named config.ini",
	        .prepare = [](const fs::path &root) -> bool {
		        return mkfifo((root / "config.ini").c_str(), 0600) == 0;
	        },
	    },
	    {
	        .label   = "a config replaced by a secure one after the open",
	        .prepare = write_secure,
	        .replace = [](const fs::path &config) -> void {
		        const auto staging = config.parent_path() / "config.next";
		        (void)WriteConfig(staging, 0644);
		        (void)std::rename(staging.c_str(), config.c_str());
	        },
	        .accepted = true,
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
		using enum ConfigReader;
		for (const auto reader : {kLoader, kRuntimeDescriptors, kVerifiedOpen}) {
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

			bool             accepted = false;
			std::string_view reader_label;
			if (reader == kRuntimeDescriptors) {
				reader_label = "descriptor opener ";
				const howdy::native::runtime_descriptors::RuntimeDescriptorSources sources{
				    .config                 = howdy::test::RequireAbsoluteTestPath(config.native()),
				    .user_models            = howdy::native::UserModelLocation({
				        .models_dir =
				            howdy::test::RequireAbsoluteTestPath((root / "models").native()),
				        .owner_uid       = geteuid(),
				        .validation_root = {.path = root},
				    }),
				    .config_owner_uid       = geteuid(),
				    .config_validation_root = {.path = root},
				};
				accepted = howdy::native::runtime_descriptors::OpenRuntimeDescriptors(
				               howdy::native::ModelUserName::Parse("alice"), sources)
				               .config.has_value();
			} else if (reader == kVerifiedOpen) {
				reader_label    = "verified opener ";
				const auto path = howdy::native::AbsolutePath::Parse(config.native());
				accepted =
				    path && howdy::native::OpenSecureConfigForRead(*path, geteuid(), {.path = root})
				                .has_value();
			} else {
				reader_label = "runtime loader ";
				accepted =
				    howdy::test::config_input::LoadRuntimeConfig(config, geteuid(), {.path = root})
				        .ok;
			}
			ok &=
			    Expect(accepted == test_case.accepted,
				       std::string(reader_label) + (test_case.accepted ? "accepts " : "rejects ") +
				           std::string(test_case.label));
		}
	}
	fs::remove_all(base, ec);
	return ok ? 0 : 1;
}
