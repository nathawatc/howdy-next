#include "app/howdy.hpp"
#include "runtime_paths/runtime_paths.hpp"
#include "support/environment.hpp"

#include <exception>
#include <iostream>

namespace howdy::native {

	auto RunHowdyEntrypoint(int argc, char **argv, HowdyDispatchFn dispatch) -> int {
		if (dispatch == nullptr) {
			std::cerr << "Error: missing Howdy dispatcher\n";
			return 1;
		}
		try {
			for (const char *name : kRuntimePathOverrideEnvVars) {
				if (environment::UnsetEnv(name)) {
					std::cerr << "Error: failed to clear Howdy path overrides\n";
					return 1;
				}
			}
			return dispatch(argc, argv);
		} catch (const std::exception &error) {
			std::cerr << "Error: " << error.what() << '\n';
		} catch (...) {
			std::cerr << "Error: unknown exception\n";
		}
		return 1;
	}

}  // namespace howdy::native
