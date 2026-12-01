#include "storage/user_models.hpp"

#include "storage_readiness/user_model_types.hpp"
#include "storage_readiness/verified_model_fd.hpp"
#include "user_model_store/internal.hpp"

#include <filesystem>
#include <string>

namespace howdy::native {

	auto LoadUserModelsFromFd(const VerifiedModelFd       &model,
	                          const std::filesystem::path &display_path,
	                          const std::string           &expected_backend,
	                          const std::string           &expected_model) -> UserModelLoadResult {
		auto document = user_model_store_internal::LoadDocumentFromFd(
		    model.Descriptor(), display_path,
		    {.backend = expected_backend, .model = expected_model, .strict_shape = false},
		    model.Owner());
		return user_model_store_internal::FlattenLoadedModels(document);
	}

}  // namespace howdy::native
