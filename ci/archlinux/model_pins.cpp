#include "model_assets/opencv_model_manifest.hpp"

#include <iostream>

auto main() -> int {
	constexpr auto models = howdy::native::OfficialOpencvModels();
	static_assert(models.size() == 2 && models.front().filename != models.back().filename);
	for (const auto &model : models) {
		std::cout << model.filename << ' ' << model.url << ' ' << model.size << ' ' << model.sha256
		          << '\n';
	}
	return std::cout.flush() ? 0 : 1;
}
