#include "base/absolute_path.hpp"
#include "cli_test/download_models_test_support.hpp"
#include "download_models/internal.hpp"

#include <algorithm>
#include <array>
#include <span>
#include <string_view>

auto main(int argc, char **argv) -> int {
	if (argc != 1) {
		namespace download = howdy::native::download_models_internal;
		namespace test     = howdy::test::download_models;
		if (argc != 3) {
			return 1;
		}
		const auto             args = std::span(argv, 3).last<2>();
		const std::string_view mode(args.front());
		const auto             dir = howdy::native::AbsolutePath::Parse(args.back());
		if (!dir || !dir->Leaf() ||
		    (mode != "--download-fixtures" && mode != "--verify-fixtures")) {
			return 1;
		}
		test::EnvVarGuard const models("HOWDY_MODELS_DIR", dir->Path().native());
		// A cache hit must validate as-is, not silently repair a missing or corrupt file.
		const auto transfer =
		    mode == "--download-fixtures" ? download::DownloadFile : test::FakeDownloadFile;
		return download::DownloadModelsMainWithDependencies(
		    {}, {
		            .download_file        = transfer,
		            .model_file_owner_uid = test::TestModelFileOwnerUid,
		            .validation_root      = {dir->Path()},
		        });
	}

	using howdy::test::download_models::RunDownloadModelsEntrypointTests;
	using howdy::test::download_models::RunDownloadModelsIntegrityTests;
	using howdy::test::download_models::RunDownloadModelsManifestTests;
	using howdy::test::download_models::RunDownloadModelsProxyTests;
	const std::array results = {
	    RunDownloadModelsEntrypointTests(),
	    RunDownloadModelsIntegrityTests(),
	    RunDownloadModelsManifestTests(),
	    RunDownloadModelsProxyTests(),
	};
	const bool ok = std::ranges::all_of(results, [](bool value) -> bool {
		return value;
	});
	return ok ? 0 : 1;
}
