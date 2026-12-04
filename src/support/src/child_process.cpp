#include "support/child_process.hpp"

#include "support/eintr.hpp"
#include "support/privilege_drop.hpp"
#include "syscalls/internal.hpp"

#include <algorithm>
#include <cerrno>
#include <span>
#include <string>
#include <vector>

#include <stdlib.h>

#include <sys/types.h>

namespace howdy::native {

	namespace {

		auto CStringVector(std::span<const std::string> text, std::vector<std::string> &owned)
		    -> std::vector<char *> {
			owned.assign(text.begin(), text.end());
			std::vector<char *> pointers;
			pointers.reserve(owned.size() + 1);
			for (auto &item : owned) {
				pointers.push_back(item.data());
			}
			pointers.push_back(nullptr);
			return pointers;
		}

		auto ContainsNul(std::span<const std::string> text) -> bool {
			return std::ranges::any_of(text, [](const std::string &item) -> bool {
				return item.contains('\0');
			});
		}

	}  // namespace

	auto RunChildAsUser(const PermanentlyDroppedPrivileges &privileges, const ChildCommand &command)
	    -> ChildOutcome {
		using enum ChildStatus;
		if (command.program == nullptr || command.arguments.empty() ||
		    command.arguments.front().empty() || ContainsNul(command.arguments) ||
		    ContainsNul(command.environment) || !privileges.Check()) {
			return {.status = kInvalidRequest};
		}

		std::vector<std::string> arguments;
		std::vector<std::string> environment;
		const auto               argv  = CStringVector(command.arguments, arguments);
		const auto               envp  = CStringVector(command.environment, environment);
		pid_t                    child = -1;
		const int                error =
		    syscalls::PosixSpawn(child, {
		                                    .program = command.program->Path().c_str(),
		                                    .argv    = argv.data(),
		                                    .envp    = envp.data(),
		                                });
		if (error != 0) {
			return {.status = kSpawnFailed, .code = error};
		}

		int status = 0;
		if (RetryOnEintr([&] -> pid_t {
			    return syscalls::Waitpid(child, status);
		    }) < 0) {
			return {.status = kStatusLost, .code = errno};
		}
		if (WIFEXITED(status)) {
			return {.status = kExited, .code = WEXITSTATUS(status)};
		}
		if (WIFSIGNALED(status)) {
			return {.status = kSignalled, .code = WTERMSIG(status)};
		}
		return {.status = kStatusLost};
	}

}  // namespace howdy::native
