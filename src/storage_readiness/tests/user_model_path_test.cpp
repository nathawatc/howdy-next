#include "base/user_names.hpp"
#include "storage_readiness/user_model_path.hpp"
#include "test_support.hpp"
#include "validated_test_values.hpp"

#include <filesystem>

namespace {

	using howdy::test::Expect;

}  // namespace

auto main() -> int {
	bool ok = true;

	const auto models_dir = howdy::test::RequireAbsoluteTestPath("/trusted/models");
	const auto model =
	    howdy::native::ResolveUserModelPath(models_dir, howdy::test::RequireModelUser("alice"));
	ok &= Expect(model && model->Path() == "/trusted/models/alice.dat",
	             "safe username resolves inside models directory");
	ok &= Expect(!howdy::native::ModelUserName::Parse("../alice"),
	             "unsafe username cannot escape models directory");
	ok &= Expect(!howdy::native::ModelUserName::Parse("alice..bob"),
	             "dot-dot username input is rejected before model path construction");

	return ok ? 0 : 1;
}
