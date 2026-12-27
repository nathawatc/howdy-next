#include "integration/process.hpp"
#include "test_outcome.hpp"
#include "test_support.hpp"

#include <cerrno>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#include <stdlib.h>
#include <unistd.h>

#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>

namespace fs = std::filesystem;

namespace {

	using Cleanup = howdy::test::TemporaryDirectory;
	using howdy::test::Require;

	auto RunHarness(const std::vector<std::string> &args, const fs::path &destdir) -> int {
		const pid_t child = fork();
		Require(child >= 0, "fork failed");
		if (child == 0) {
			if (setenv("DESTDIR", destdir.c_str(), 1) != 0 ||
			    setenv("CMAKE_INSTALL_MODE", "REL_SYMLINK", 1) != 0) {
				_exit(126);
			}
			std::vector<std::string> command = {"bash"};
			for (std::size_t index = 1; index < args.size(); ++index) {
				command.push_back(args.at(index));
			}
			std::vector<char *> arguments;
			arguments.reserve(command.size() + 1);
			for (auto &argument : command) {
				arguments.push_back(argument.data());
			}
			arguments.push_back(nullptr);
			execvp("bash", arguments.data());
			_exit(127);
		}
		int status = 0;
		while (waitpid(child, &status, 0) < 0) {
			Require(errno == EINTR, "waitpid failed");
		}
		Require(WIFEXITED(status), "harness terminated by signal");  // NOLINT(misc-include-cleaner)
		return WEXITSTATUS(status);                                  // NOLINT(misc-include-cleaner)
	}

	auto EmptyDirectory(const fs::path &path) -> bool {
		return fs::directory_iterator(path) == fs::directory_iterator();
	}

}  // namespace

auto main(int argc, char **argv) -> int {
	if (argc != 11) {
		std::cerr << "usage: installed_pam_install_environment_test HARNESS PATH_VALIDATOR "
		             "STATE_VERIFIER BUILD PREFIX "
		             "PAM_DIR HELPER_DIR CONFIG_DIR USER_MODELS_DIR --install-only\n";
		return 2;
	}
	try {
		const auto args = howdy::test::integration::CopyArguments(argc, argv);
		Require(args.back() == "--install-only", "expected --install-only");
		const auto created = howdy::test::CreateTempDirectory("howdy-install-environment.");
		if (!created.has_value()) {
			Require(false, "cannot create fixture directory");
			return 1;
		}
		const fs::path &fixture = *created;
		const Cleanup   cleanup(fixture);
		Require(chmod(fixture.c_str(), 0777) == 0, "cannot set fixture permissions");
		const auto hostile_destdir = fixture / "destdir";
		const auto redirect_target = fixture / "redirect-target";
		Require(fs::create_directory(hostile_destdir) && fs::create_directory(redirect_target),
		        "cannot create hostile DESTDIR fixtures");
		Require(chmod(hostile_destdir.c_str(), 0777) == 0 &&
		            chmod(redirect_target.c_str(), 0777) == 0,
		        "cannot set hostile directory permissions");
		fs::create_symlink(redirect_target, hostile_destdir / "opt");

		const int status = RunHarness(args, hostile_destdir);
		Require(status == 0 || status == howdy::test::kSkip,
		        "privileged harness failed with status " + std::to_string(status));
		Require(!fs::exists(args.at(5)) && !fs::is_symlink(fs::symlink_status(args.at(5))),
		        "trusted isolated installation remains after harness cleanup");
		Require(fs::is_directory(fs::symlink_status(hostile_destdir)) &&
		            fs::is_directory(fs::symlink_status(redirect_target)),
		        "hostile DESTDIR fixture was removed or replaced");
		Require(fs::is_symlink(hostile_destdir / "opt") &&
		            fs::read_symlink(hostile_destdir / "opt") == redirect_target,
		        "hostile DESTDIR fixture symlink changed");
		for (const auto &entry : fs::directory_iterator(hostile_destdir)) {
			Require(entry.path() == hostile_destdir / "opt",
			        "installation wrote below hostile DESTDIR: " + entry.path().string());
		}
		Require(EmptyDirectory(redirect_target), "installation followed hostile DESTDIR symlink");
		Require(fs::remove_all(fixture) != 0, "cannot remove hostile DESTDIR fixture");
		if (status == howdy::test::kSkip) {
			return howdy::test::Skip("privileged install harness unavailable").exit_code;
		}
		std::cout << "Privileged install harness environment isolation: passed\n";
		return 0;
	} catch (const std::exception &error) {
		std::cerr << error.what() << '\n';
		return 1;
	}
}
