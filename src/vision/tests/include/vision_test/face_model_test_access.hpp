#pragma once

#include "face_model/internal.hpp"
#include "runtime_paths/runtime_paths.hpp"

#include <utility>

namespace howdy::native {
	class FaceModelTestAccess {
	public:
		using Backend = FaceModel::Backend;

		static auto Create(const FaceConfig &config, Backend backend) -> FaceModel {
			return {config, ResolveModelsDir(), std::move(backend)};
		}
	};

}  // namespace howdy::native
