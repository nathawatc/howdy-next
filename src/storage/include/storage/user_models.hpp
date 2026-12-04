#pragma once

#include "storage_readiness/user_model_types.hpp"
#include "storage_readiness/verified_model_fd.hpp"

#include <filesystem>
#include <string>

namespace howdy::native {

	// Read from the checked descriptor without changing its shared position.
	// The display path only labels the source in diagnostics.
	[[nodiscard]] auto
	LoadUserModelsFromFd(const VerifiedModelFd &model, const std::filesystem::path &display_path,
	                     const std::string &expected_backend, const std::string &expected_model)
	    -> UserModelLoadResult;

}  // namespace howdy::native
