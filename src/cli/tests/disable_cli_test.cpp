#include "base/absolute_path.hpp"
#include "command_catalog/command_invocation.hpp"
#include "config/config_utils.hpp"
#include "config/runtime_config_loader.hpp"
#include "config_schema/runtime_config.hpp"
#include "disable/internal.hpp"
#include "runtime_paths/runtime_paths.hpp"
#include "support/file_lock.hpp"
#include "test_support.hpp"
#include "validated_test_values.hpp"

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <system_error>
#include <tuple>
#include <utility>

#include <stdlib.h>

#include <sys/stat.h>

namespace {

	using howdy::test::Expect;
	using howdy::test::ReadFile;
	using howdy::test::WriteFile;

	using howdy::native::ConfigWriteResult;
	using howdy::native::ConfigWriteStatus;
	using howdy::native::RuntimeConfigLoadResult;
	using howdy::native::RuntimeConfigLoadStatus;
	using howdy::native::disable_internal::DisableDependencies;

	struct TestContext {
		int                     resolver_calls = 0;
		int                     loader_calls   = 0;
		int                     updater_calls  = 0;
		std::filesystem::path   resolved_path  = "/test/howdy/config.ini";
		std::filesystem::path   loader_path;
		std::filesystem::path   updater_path;
		std::string             updater_key;
		std::string             updater_value;
		RuntimeConfigLoadResult load_result;
		ConfigWriteResult       updater_result = {.status = ConfigWriteStatus::kOk};
	};

	struct RunResult {
		int         exit_code;
		std::string stdout_output;
		std::string stderr_output;
	};

	auto LoadedConfig(bool disabled) -> RuntimeConfigLoadResult {
		howdy::native::RuntimeConfig config;
		config.core.disabled = disabled;
		return {
		    .ok     = true,
		    .status = RuntimeConfigLoadStatus::kOk,
		    .config = std::move(config),
		};
	}

	auto ResolveConfigPath(void *raw_context) -> howdy::native::RuntimePathResult {
		auto &context = *static_cast<TestContext *>(raw_context);
		++context.resolver_calls;
		return howdy::test::RequireAbsoluteTestPath(context.resolved_path.native());
	}

	auto LoadRuntimeConfig(void *raw_context, const howdy::native::AbsolutePath &config_path)
	    -> RuntimeConfigLoadResult {
		auto &context = *static_cast<TestContext *>(raw_context);
		++context.loader_calls;
		context.loader_path = config_path.Path();
		return context.load_result;
	}

	auto UpdateConfigValue(void *raw_context, const howdy::native::AbsolutePath &config_path,
	                       const howdy::native::ConfigValueUpdate &update) -> ConfigWriteResult {
		auto &context = *static_cast<TestContext *>(raw_context);
		++context.updater_calls;
		context.updater_path  = config_path.Path();
		context.updater_key   = update.key;
		context.updater_value = update.value;
		return context.updater_result;
	}

	auto DependenciesFor(TestContext &context) -> DisableDependencies {
		return {
		    .context             = &context,
		    .resolve_config_path = ResolveConfigPath,
		    .load_runtime_config = LoadRuntimeConfig,
		    .update_config_value = UpdateConfigValue,
		};
	}

	auto RunDisable(const howdy::native::CommandInvocation &invocation,
	                const DisableDependencies              &dependencies) -> RunResult {
		std::ostringstream const stdout_stream;
		std::ostringstream const stderr_stream;
		auto                    *old_stdout = std::cout.rdbuf(stdout_stream.rdbuf());
		auto                    *old_stderr = std::cerr.rdbuf(stderr_stream.rdbuf());
		const int                exit_code =
		    howdy::native::disable_internal::DisableMainWithDependencies(invocation, dependencies);
		std::cout.rdbuf(old_stdout);
		std::cerr.rdbuf(old_stderr);
		return {
		    .exit_code     = exit_code,
		    .stdout_output = stdout_stream.str(),
		    .stderr_output = stderr_stream.str(),
		};
	}

	auto ExpectNoCalls(const TestContext &context, const std::string &message) -> bool {
		return Expect(context.resolver_calls == 0 && context.loader_calls == 0 &&
		                  context.updater_calls == 0,
		              message);
	}

	auto ExpectUpdate(const TestContext &context, const std::string &value,
	                  const std::string &message) -> bool {
		bool ok = true;
		ok &= Expect(context.updater_calls == 1, message + " calls updater once");
		ok &= Expect(context.updater_path == context.resolved_path, message + " passes path");
		ok &= Expect(context.updater_key == "disabled", message + " passes key");
		ok &= Expect(context.updater_value == value, message + " passes value");
		return ok;
	}

	auto RunBoundaryAwareDisable(const std::string           &argument,
	                             const std::filesystem::path &temp_root) -> int {
		return howdy::native::disable_internal::DisableMainWithValidationRoot(
		    {.positionals = {argument}}, {temp_root});
	}

	auto BoundaryAwareEntrypointIntegration() -> bool {
		namespace fs = std::filesystem;

		bool                             ok        = true;
		const fs::path                   temp_root = fs::current_path() / "howdy-disable-cli-test";
		const fs::path                   config_path = temp_root / "config.ini";
		const char                      *old_config  = std::getenv("HOWDY_CONFIG");
		const std::optional<std::string> saved_config =
		    old_config == nullptr ? std::nullopt : std::optional<std::string>{old_config};
		std::error_code error;

		fs::remove_all(temp_root, error);
		error.clear();
		fs::create_directories(temp_root, error);
		ok &= Expect(!error, "integration creates temp directory");
		ok &= Expect(chmod(temp_root.c_str(), 0755) == 0, "integration secures temp directory");
		ok &= Expect(setenv("HOWDY_CONFIG", config_path.c_str(), 1) == 0,
		             "integration sets config path");
		ok &= Expect(WriteFile(config_path, "[core]\ndisabled = false\n"),
		             "integration writes enabled config");
		ok &= Expect(chmod(config_path.c_str(), 0644) == 0, "integration secures config file");
		ok &= Expect(RunBoundaryAwareDisable("true", temp_root) == 0,
		             "boundary-aware disable succeeds");
		ok &= Expect(fs::exists(howdy::native::LockFilePath(config_path), error) && !error,
		             "boundary-aware disable takes the config lock");
		ok &= Expect(ReadFile(config_path).contains("disabled = true\n"),
		             "boundary-aware disable persists");
		ok &= Expect(RunBoundaryAwareDisable("false", temp_root) == 0,
		             "boundary-aware enable succeeds");
		ok &= Expect(ReadFile(config_path).contains("disabled = false\n"),
		             "boundary-aware enable persists");

		const std::string invalid_runtime_config = "[video]\ntimeout = 0\n";
		ok &= Expect(WriteFile(config_path, invalid_runtime_config),
		             "integration writes invalid runtime config");
		ok &= Expect(RunBoundaryAwareDisable("true", temp_root) == 1,
		             "boundary-aware disable rejects invalid runtime config");
		ok &= Expect(ReadFile(config_path) == invalid_runtime_config,
		             "rejected invalid runtime config remains unchanged");

		const fs::path insecure_dir  = temp_root / "insecure-config-dir";
		const fs::path insecure_path = insecure_dir / "config.ini";
		fs::create_directories(insecure_dir, error);
		ok &= Expect(!error, "integration creates insecure directory");
		ok &= Expect(WriteFile(insecure_path, "[core]\ndisabled = false\n"),
		             "integration writes insecure config");
		ok &= Expect(chmod(insecure_dir.c_str(), 0777) == 0,
		             "integration makes config directory insecure");
		ok &= Expect(setenv("HOWDY_CONFIG", insecure_path.c_str(), 1) == 0,
		             "integration selects insecure config");
		ok &= Expect(RunBoundaryAwareDisable("true", temp_root) == 1,
		             "boundary-aware disable rejects insecure directory");
		ok &= Expect(ReadFile(insecure_path).contains("disabled = false\n"),
		             "rejected insecure config remains unchanged");

		if (saved_config.has_value()) {
			setenv("HOWDY_CONFIG", saved_config->c_str(), 1);
		} else {
			unsetenv("HOWDY_CONFIG");
		}
		chmod(insecure_dir.c_str(), 0755);
		fs::remove_all(temp_root, error);
		return ok;
	}

}  // namespace

auto main() -> int {
	bool ok = true;

	{
		TestContext context;
		const auto  result = RunDisable({.positionals = {"invalid"}}, DependenciesFor(context));
		ok &= Expect(result.exit_code == 1, "invalid argument returns 1");
		ok &= Expect(result.stdout_output ==
		                 "Invalid value; use 0 or false to enable, or 1 or true to disable Howdy\n",
		             "invalid argument stdout exact");
		ok &= Expect(result.stderr_output.empty(), "invalid argument stderr empty");
		ok &= ExpectNoCalls(context, "invalid argument skips dependencies");
	}

	for (const auto &[argument, initially_disabled, value] : {
	         std::tuple{"1", false, "true"},
	         std::tuple{"true", false, "true"},
	         std::tuple{"0", true, "false"},
	         std::tuple{"false", true, "false"},
	     }) {
		TestContext context;
		context.load_result = LoadedConfig(initially_disabled);
		const auto result =
		    RunDisable({.positionals = {std::string(argument)}}, DependenciesFor(context));
		ok &= Expect(result.exit_code == 0, std::string(argument) + " alias succeeds");
		ok &= ExpectUpdate(context, value, std::string(argument) + " alias");
	}

	for (const int missing_callback : {0, 1, 2}) {
		TestContext context;
		auto        dependencies = DependenciesFor(context);
		if (missing_callback == 0) {
			dependencies.resolve_config_path = nullptr;
		} else if (missing_callback == 1) {
			dependencies.load_runtime_config = nullptr;
		} else {
			dependencies.update_config_value = nullptr;
		}
		const auto result = RunDisable({.positionals = {"1"}}, dependencies);
		ok &= Expect(result.exit_code == 1, "null dependency returns 1");
		ok &= Expect(result.stdout_output.empty() && result.stderr_output.empty(),
		             "null dependency streams empty");
		ok &= ExpectNoCalls(context, "null dependency skips callbacks");
	}

	for (const auto &[status, error] : {
	         std::pair{RuntimeConfigLoadStatus::kPathError, "config path failed"},
	         std::pair{RuntimeConfigLoadStatus::kParseError, "config parse failed"},
	         std::pair{RuntimeConfigLoadStatus::kInvalidRuntimeValue, "config validation failed"},
	         std::pair{RuntimeConfigLoadStatus::kOk, "missing typed config"},
	     }) {
		TestContext context;
		context.load_result = {.status = status, .error_message = error};
		const auto result   = RunDisable({.positionals = {"1"}}, DependenciesFor(context));
		ok &= Expect(result.exit_code == 1, "load failure returns 1");
		ok &= Expect(result.stdout_output.empty(), "load failure stdout empty");
		ok &=
		    Expect(result.stderr_output == std::string(error) + "\n", "load failure stderr exact");
		ok &= Expect(context.resolver_calls == 1 && context.loader_calls == 1,
		             "load failure resolves and loads once");
		ok &= Expect(context.loader_path == context.resolved_path, "loader receives resolved path");
		ok &= Expect(context.updater_calls == 0, "load failure skips updater");
	}

	for (const auto &[argument, disabled, value] :
	     {std::tuple{"1", true, "true"}, std::tuple{"0", false, "false"}}) {
		TestContext context;
		context.load_result = LoadedConfig(disabled);
		const auto result =
		    RunDisable({.positionals = {std::string(argument)}}, DependenciesFor(context));
		ok &= Expect(result.exit_code == 1, "unchanged state returns 1");
		const auto *const expected_state = disabled ? "disabled" : "enabled";
		ok &=
		    Expect(result.stdout_output == std::string("Howdy is already ") + expected_state + "\n",
			       "unchanged state stdout exact");
		ok &= Expect(result.stderr_output.empty(), "unchanged state stderr empty");
		ok &= Expect(context.updater_calls == 0, "unchanged state skips updater");
	}

	for (const auto &[error, output] : {
	         std::pair{"atomic install failed", "atomic install failed\n"},
	         std::pair{"", "Failed to update \"disabled\" config option\n"},
	     }) {
		TestContext context;
		context.load_result    = LoadedConfig(false);
		context.updater_result = {.status = ConfigWriteStatus::kInstallFailed, .message = error};
		const auto result      = RunDisable({.positionals = {"true"}}, DependenciesFor(context));
		ok &= Expect(result.exit_code == 1, "updater failure returns 1");
		ok &= Expect(result.stdout_output == output, "updater failure stdout exact");
		ok &= Expect(result.stderr_output.empty(), "updater failure stderr empty");
		ok &= Expect(!result.stdout_output.contains("Howdy is now disabled"),
		             "updater failure omits success");
		ok &= ExpectUpdate(context, "true", "updater failure");
	}

	{
		TestContext context;
		context.load_result = LoadedConfig(false);
		const auto result   = RunDisable({.positionals = {"true"}}, DependenciesFor(context));
		ok &= Expect(result.exit_code == 0, "disable success returns 0");
		ok &= Expect(result.stdout_output == "Howdy is now disabled\n",
		             "disable success stdout exact");
		ok &= Expect(result.stderr_output.empty(), "disable success stderr empty");
		ok &= Expect(context.resolver_calls == 1 && context.loader_calls == 1 &&
		                 context.updater_calls == 1,
		             "disable success calls each dependency once");
	}

	{
		TestContext context;
		context.load_result = LoadedConfig(true);
		const auto result   = RunDisable({.positionals = {"false"}}, DependenciesFor(context));
		ok &= Expect(result.exit_code == 0, "enable success returns 0");
		ok &=
		    Expect(result.stdout_output == "Howdy is now enabled\n", "enable success stdout exact");
		ok &= Expect(result.stderr_output.empty(), "enable success stderr empty");
		ok &= ExpectUpdate(context, "false", "enable success");
	}

	{
		TestContext context;
		const auto  result = RunDisable({}, DependenciesFor(context));
		ok &= Expect(result.exit_code == 1 && result.stdout_output.empty() &&
		                 result.stderr_output.empty(),
		             "missing positional argument fails closed");
		ok &= Expect(context.resolver_calls == 0 && context.loader_calls == 0 &&
		                 context.updater_calls == 0,
		             "missing positional invokes no dependency");
	}

	ok &= BoundaryAwareEntrypointIntegration();

	return ok ? 0 : 1;
}
