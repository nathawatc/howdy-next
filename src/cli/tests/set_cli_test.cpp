#include "base/absolute_path.hpp"
#include "command_catalog/command_invocation.hpp"
#include "config/config_utils.hpp"
#include "runtime_paths/runtime_paths.hpp"
#include "set/internal.hpp"
#include "support/file_lock.hpp"
#include "test_support.hpp"
#include "validated_test_values.hpp"

#include <filesystem>
#include <iostream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <sys/stat.h>

namespace {

	using howdy::test::Expect;

	using howdy::native::ConfigWriteResult;
	using howdy::native::ConfigWriteStatus;
	using howdy::native::set_internal::SetDependencies;

	struct TestContext {
		std::filesystem::path config_path   = "/test/howdy/config.ini";
		int                   resolve_calls = 0;
		int                   update_calls  = 0;
		std::filesystem::path received_path;
		std::string           received_key;
		std::string           received_value;
		ConfigWriteResult     update_result = {.status = ConfigWriteStatus::kOk};
	};

	struct RunResult {
		int         exit_code;
		std::string output;
	};

	auto ResolveConfigPath(void *context) -> howdy::native::RuntimePathResult {
		auto &test_context = *static_cast<TestContext *>(context);
		++test_context.resolve_calls;
		return howdy::test::RequireAbsoluteTestPath(test_context.config_path.native());
	}

	auto UpdateConfigValue(void *context, const howdy::native::AbsolutePath &config_path,
	                       const howdy::native::ConfigValueUpdate &update) -> ConfigWriteResult {
		auto &test_context = *static_cast<TestContext *>(context);
		++test_context.update_calls;
		test_context.received_path  = config_path.Path();
		test_context.received_key   = update.key;
		test_context.received_value = update.value;
		return test_context.update_result;
	}

	auto DependenciesFor(TestContext &context) -> SetDependencies {
		return {
		    .context             = &context,
		    .resolve_config_path = ResolveConfigPath,
		    .update_config_value = UpdateConfigValue,
		};
	}

	auto RunSet(const howdy::native::CommandInvocation &invocation,
	            const SetDependencies                  &dependencies) -> RunResult {
		std::ostringstream const output;
		auto                    *previous_buffer = std::cout.rdbuf(output.rdbuf());
		const int                exit_code =
		    howdy::native::set_internal::SetMainWithDependencies(invocation, dependencies);
		std::cout.rdbuf(previous_buffer);
		return {.exit_code = exit_code, .output = output.str()};
	}

	auto ProductionSetLocksAndWrites() -> bool {
		const auto directory = howdy::test::CreateTempDirectory("howdy-set-cli-test-");
		if (!directory.has_value()) {
			return Expect(false, "integration creates temp directory");
		}
		const howdy::test::TemporaryDirectory        guard(*directory);
		const auto                                   config_path = guard.Path() / "config.ini";
		const howdy::test::ScopedEnvironmentVariable config_env("HOWDY_CONFIG",
		                                                        config_path.string());
		bool ok = Expect(chmod(guard.Path().c_str(), 0755) == 0 &&
		                     howdy::test::WriteFile(config_path, "[core]\ndisabled = false\n") &&
		                     chmod(config_path.c_str(), 0644) == 0,
		                 "integration writes a secure config");
		std::ostringstream const output;
		auto                    *previous_buffer = std::cout.rdbuf(output.rdbuf());
		const int                exit_code = howdy::native::set_internal::SetMainWithValidationRoot(
		    {.positionals = {"disabled", "true"}}, {guard.Path()});
		std::cout.rdbuf(previous_buffer);
		ok &= Expect(exit_code == 0 &&
		                 howdy::test::ReadFile(config_path) == "[core]\ndisabled = true\n",
		             "production set updates the config: " + output.str());
		ok &= Expect(std::filesystem::exists(howdy::native::LockFilePath(config_path)),
		             "production set takes the config lock");
		return ok;
	}

}  // namespace

auto main() -> int {
	bool ok = ProductionSetLocksAndWrites();

	{
		TestContext context{
		    .update_result =
		        {
		            .status  = ConfigWriteStatus::kInvalidRequest,
		            .message = "Config values must be single-line scalars and cannot start with [",
		        },
		};
		const auto result =
		    RunSet({.positionals = {"key", "line\nbreak"}}, DependenciesFor(context));
		ok &= Expect(result.exit_code == 1, "updater scalar failure aborts");
		ok &= Expect(result.output ==
		                 "Config values must be single-line scalars and cannot start with [\n",
		             "updater scalar failure prints diagnostic");
		ok &= Expect(context.resolve_calls == 1, "updater scalar failure resolves path first");
		ok &= Expect(context.update_calls == 1, "updater scalar failure invokes updater once");
		ok &= Expect(context.received_key == "key" && context.received_value == "line\nbreak",
		             "updater scalar failure passes key and value unchanged");
		ok &= Expect(!result.output.contains("Config option updated"),
		             "updater scalar failure omits success output");
	}

	{
		TestContext context;
		const auto  result = RunSet({.positionals = {"key", "-value"}}, DependenciesFor(context));
		ok &= Expect(result.exit_code == 0, "end-of-options value update succeeds");
		ok &= Expect(context.received_key == "key" && context.received_value == "-value",
		             "end-of-options preserves option-looking config value");
	}

	{
		TestContext context;
		const auto  result =
		    RunSet({.positionals = {"sface_threshold", "0.363"}}, DependenciesFor(context));
		ok &= Expect(result.exit_code == 0, "successful update succeeds");
		ok &= Expect(result.output == "Config option updated\n", "success output exact");
		ok &= Expect(context.resolve_calls == 1, "success calls resolver once");
		ok &= Expect(context.update_calls == 1, "success calls updater once");
		ok &= Expect(context.received_path == context.config_path, "updater receives path");
		ok &= Expect(context.received_key == "sface_threshold", "updater receives key");
		ok &= Expect(context.received_value == "0.363", "updater receives value");
	}

	for (const auto &[error, expected_output] : {
	         std::pair{std::string("invalid config"), std::string("invalid config\n")},
	         std::pair{std::string(), std::string("Failed to update config option\n")},
	     }) {
		TestContext context{
		    .update_result = {.status = ConfigWriteStatus::kInstallFailed, .message = error},
		};
		const auto result = RunSet({.positionals = {"key", "value"}}, DependenciesFor(context));
		ok &= Expect(result.exit_code == 1, "updater failure aborts");
		ok &= Expect(result.output == expected_output, "updater failure output exact");
		ok &= Expect(!result.output.contains("Config option updated"),
		             "failure omits success output");
	}

	{
		TestContext context;
		auto        dependencies         = DependenciesFor(context);
		dependencies.resolve_config_path = nullptr;
		const auto result                = RunSet({.positionals = {"key", "value"}}, dependencies);
		ok &= Expect(result.exit_code == 1, "null resolver aborts");
		ok &= Expect(result.output.empty(), "null resolver prints nothing");
		ok &= Expect(context.resolve_calls == 0 && context.update_calls == 0,
		             "null resolver calls no dependencies");
	}

	{
		TestContext context;
		auto        dependencies         = DependenciesFor(context);
		dependencies.update_config_value = nullptr;
		const auto result                = RunSet({.positionals = {"key", "value"}}, dependencies);
		ok &= Expect(result.exit_code == 1, "null updater aborts");
		ok &= Expect(result.output.empty(), "null updater prints nothing");
		ok &= Expect(context.resolve_calls == 0 && context.update_calls == 0,
		             "null updater calls no dependencies");
	}

	{
		TestContext context;
		for (const auto &positionals : {
		         std::vector<std::string>{},
		         std::vector<std::string>{"key"},
		     }) {
			const auto result = RunSet({.positionals = positionals}, DependenciesFor(context));
			ok &= Expect(result.exit_code == 1 && result.output.empty(),
			             "missing positional arguments abort without output");
		}
		ok &= Expect(context.resolve_calls == 0 && context.update_calls == 0,
		             "missing positional arguments invoke no dependencies");
	}

	return ok ? 0 : 1;
}
