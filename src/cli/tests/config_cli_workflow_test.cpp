#include "base/absolute_path.hpp"
#include "cli_test/config_cli_test_support.hpp"
#include "config/edit_session.hpp"
#include "config/workflow.hpp"
#include "config_schema/config_limits.hpp"
#include "support/invoking_user.hpp"
#include "support_testing/forge_capability.hpp"
#include "test_support.hpp"

#include <array>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <iostream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include <unistd.h>

#include <sys/stat.h>

namespace howdy::test::config_cli {

	using howdy::test::Expect;
	using howdy::test::ReadFile;
	using howdy::test::WriteFile;

	using howdy::native::config_internal::ConfigEditDependencies;
	using howdy::native::config_internal::ConfigEditSession;
	using howdy::native::config_internal::ConfigEditStatus;
	using howdy::native::config_internal::EditorRunResult;

	namespace {

		namespace fs = std::filesystem;

		constexpr std::string_view kWorkflowOriginalContent = "[core]\ndisabled = false\n";
		constexpr std::string_view kEditedContent           = "[core]\ndisabled = true\n";

		struct TestContext {
			std::string                           editor = "nano";
			std::string                           edited_content{kEditedContent};
			howdy::native::InvokingIdentityResult invoking_identity = {
			    .status = howdy::native::InvokingIdentityStatus::kResolved,
			    .user   = howdy::native::support_testing::InvokingUserTestAccess::ForgeForTest({
			        .uid  = geteuid(),
			        .gid  = getegid(),
			        .name = "alice",
			    }),
			};
			EditorRunResult                       editor_result      = EditorRunResult::kSucceeded;
			int                                   editor_ready_calls = 0;
			int                                   editor_calls       = 0;
			bool                                  delete_temp_in_editor    = false;
			bool                                  throw_from_select_editor = false;
			fs::path                              recorded_temp_path;
			std::string                           recorded_editor;
			std::string                           recorded_user;
			std::function<void(const fs::path &)> on_editor;
		};

		class TestDirectoryFixture {
		public:
			TestDirectoryFixture()
			    : temp_root_([] -> fs::path {
				    const auto created = howdy::test::CreateTempDirectory("howdy-workflow-test-");
				    if (!created.has_value()) {
					    throw std::runtime_error("failed to create test directory");
				    }
				    return *created;
			    }())
			    , config_path_(temp_root_.Path() / "config.ini") {
				Require(chmod(temp_root_.Path().c_str(), 0700) == 0 &&
				            WriteFile(config_path_, kWorkflowOriginalContent) &&
				            chmod(config_path_.c_str(), 0644) == 0,
				        "prepare workflow config fixture");
			}

			[[nodiscard]] auto TempRoot() const -> const fs::path & {
				return temp_root_.Path();
			}

			[[nodiscard]] auto ConfigPath() const -> const fs::path & {
				return config_path_;
			}

		private:
			howdy::test::TemporaryDirectory temp_root_;
			fs::path                        config_path_;
		};

		struct RunResult {
			int         exit_code;
			std::string output;
		};

		auto ResolveInvokingIdentity(void *raw) -> howdy::native::InvokingIdentityResult {
			auto &context = *static_cast<TestContext *>(raw);
			return std::move(context.invoking_identity);
		}

		auto SelectEditorPreference(void *raw) -> std::string {
			auto const &context = *static_cast<TestContext *>(raw);
			if (context.throw_from_select_editor) {
				throw std::runtime_error("test editor exception");
			}
			return context.editor;
		}

		auto RunEditor(void *raw, const std::string &editor,
		               const howdy::native::AbsolutePath                &temp_path,
		               const std::optional<howdy::native::InvokingUser> &user) -> EditorRunResult {
			auto &context              = *static_cast<TestContext *>(raw);
			context.recorded_editor    = editor;
			context.recorded_temp_path = temp_path.Path();
			context.recorded_user      = user ? user->Name() : std::string{};
			++context.editor_calls;

			if (context.on_editor) {
				context.on_editor(temp_path.Path());
			} else if (context.delete_temp_in_editor) {
				Require(fs::remove(temp_path.Path()), "editor removes temporary config");
			} else {
				Require(WriteFile(temp_path.Path(), context.edited_content),
				        "editor writes temporary config");
			}
			return context.editor_result;
		}

		void EditorReady(void *raw) {
			auto &context = *static_cast<TestContext *>(raw);
			++context.editor_ready_calls;
		}

		auto DependenciesFor(TestContext &context, const fs::path &temp_root)
		    -> ConfigEditDependencies {
			return {
			    .context                   = &context,
			    .resolve_invoking_identity = ResolveInvokingIdentity,
			    .select_editor_preference  = SelectEditorPreference,
			    .run_editor                = RunEditor,
			    .validation_root           = {temp_root},
			};
		}

		auto RunConfig(const ConfigEditDependencies &dependencies, const fs::path &config_path)
		    -> RunResult {
			ScopedEnvironmentVariable const config_env("HOWDY_CONFIG", config_path.string());
			std::ostringstream const        output;
			StreamRedirect const            stdout_guard(std::cout, output.rdbuf());
			const int                       exit_code =
			    howdy::native::config_internal::ConfigMainWithDependencies({}, dependencies);
			return {.exit_code = exit_code, .output = output.str()};
		}

		auto StdoutRestoresAfterCallbackException() -> bool {
			bool                       ok = true;
			std::ostringstream const   restored_output;
			StreamRedirect const       outer_stdout_guard(std::cout, restored_output.rdbuf());
			auto const                *original_stdout = std::cout.rdbuf();
			TestDirectoryFixture const fixture;
			TestContext                context;
			context.throw_from_select_editor = true;
			bool exception_observed          = false;
			try {
				(void)RunConfig(DependenciesFor(context, fixture.TempRoot()), fixture.ConfigPath());
			} catch (const std::runtime_error &) {
				exception_observed = true;
			}
			ok &= Expect(exception_observed, "editor callback exception escapes test runner");
			ok &= Expect(std::cout.rdbuf() == original_stdout,
			             "stdout buffer restores after callback exception");
			std::cout << "stdout-restored-marker";
			ok &= Expect(restored_output.str() == "stdout-restored-marker",
			             "stdout marker reaches restored buffer");
			return ok;
		}

		auto InvokingIdentityFailuresAbortEdit() -> bool {
			bool ok = true;
			for (const auto &[identity_status, expected_output] :
			     std::array<std::pair<howdy::native::InvokingIdentityStatus, std::string>, 2>{
			         std::pair{howdy::native::InvokingIdentityStatus::kInvalid,
					           "Invalid privilege-wrapper identity; config edit aborted\n"},
			         std::pair{howdy::native::InvokingIdentityStatus::kConflicting,
					           "Conflicting privilege-wrapper identity; config edit aborted\n"},
			     }) {
				TestDirectoryFixture const fixture;
				TestContext                context;
				context.invoking_identity = {.status = identity_status};
				const auto result =
				    RunConfig(DependenciesFor(context, fixture.TempRoot()), fixture.ConfigPath());
				ok &= Expect(result.exit_code == 1 && result.output == expected_output,
				             "invalid invoking identity aborts config edit");
				ok &= Expect(context.editor_calls == 0,
				             "invalid invoking identity launches no editor callback");
				ok &= Expect(context.editor_ready_calls == 0,
				             "invalid invoking identity skips editor-ready callback");
			}
			return ok;
		}

		auto MissingDependenciesFailClosed() -> bool {
			bool ok = true;
			{
				TestContext             context;
				const ConfigEditSession session(ConfigEditDependencies{});
				const auto result = session.Run({.context = &context, .editor_ready = EditorReady});
				ok &= Expect(result.status == ConfigEditStatus::kDependenciesUnavailable,
				             "empty dependencies session reports unavailable dependencies");
				ok &= Expect(context.editor_calls == 0,
				             "empty dependencies session invokes no editor");
			}

			for (std::size_t missing = 0; missing < 3; ++missing) {
				TestDirectoryFixture const fixture;
				TestContext                context;
				auto dependencies = DependenciesFor(context, fixture.TempRoot());
				switch (missing) {
					case 0:
						dependencies.resolve_invoking_identity = nullptr;
						break;
					case 1:
						dependencies.select_editor_preference = nullptr;
						break;
					case 2:
						dependencies.run_editor = nullptr;
						break;
					default:
						break;
				}

				const ConfigEditSession session(dependencies);
				const auto result = session.Run({.context = &context, .editor_ready = EditorReady});
				ok &= Expect(result.status == ConfigEditStatus::kDependenciesUnavailable,
				             "incomplete dependencies session reports unavailable dependencies");
				ok &= Expect(result.error.empty() && result.temp_path.empty() &&
				                 result.editor.empty(),
				             "incomplete dependencies result has no side effects");
				ok &= Expect(context.editor_calls == 0,
				             "incomplete dependencies session invokes no callbacks");
				ok &= Expect(context.editor_ready_calls == 0,
				             "incomplete dependencies session skips ready callback");

				const auto run_result = RunConfig(dependencies, fixture.ConfigPath());
				ok &= Expect(run_result.exit_code == 1 && run_result.output.empty(),
				             "missing dependency aborts silently from ConfigMainWithDependencies");
			}
			return ok;
		}

		auto EditorSelectionAndSecurityWorkflow() -> bool {
			bool ok = true;
			{
				TestDirectoryFixture const fixture;
				TestContext                context;
				context.editor = {};
				const auto result =
				    RunConfig(DependenciesFor(context, fixture.TempRoot()), fixture.ConfigPath());
				ok &= Expect(result.exit_code == 1 &&
				                 result.output == "Error: No suitable text editor found.\n"
				                                  "Set EDITOR to an executable name or path, or "
				                                  "install one of: micro, nano, vi.\n",
				             "no editor output exact");
				ok &= Expect(context.editor_calls == 0, "no editor stops before launching");
			}

			{
				TestDirectoryFixture const fixture;
				TestContext                context;
				ok &= Expect(chmod(fixture.ConfigPath().c_str(), 0777) == 0, "make config unsafe");
				const auto result =
				    RunConfig(DependenciesFor(context, fixture.TempRoot()), fixture.ConfigPath());
				ok &= Expect(result.exit_code == 1, "unsafe path fails");
				ok &= Expect(result.output.contains("Config file must not be group-writable"),
				             "unsafe path output contains security error");
				ok &= Expect(context.editor_calls == 0, "unsafe path stops before editor");
			}
			return ok;
		}

		auto EditedTempOwnerIsChecked() -> bool {
			bool ok = true;
			{
				// Without a privilege wrapper the editor runs as the current user.
				TestDirectoryFixture const fixture;
				TestContext                context;
				context.invoking_identity = {
				    .status = howdy::native::InvokingIdentityStatus::kNoWrapperIdentity,
				};
				const auto result =
				    RunConfig(DependenciesFor(context, fixture.TempRoot()), fixture.ConfigPath());
				ok &= Expect(result.exit_code == 0 &&
				                 ReadFile(fixture.ConfigPath()) == kEditedContent,
				             "edit without wrapper identity accepts file owned by current user");
			}
			{
				TestDirectoryFixture const fixture;
				TestContext                context;
				bool                       replaced = false;
				context.on_editor = [&replaced](const fs::path &temp_path) -> void {
					replaced =
					    unlink(temp_path.c_str()) == 0 && mkfifo(temp_path.c_str(), 0600) == 0;
				};
				ScopedEnvironmentVariable const config_env("HOWDY_CONFIG",
				                                           fixture.ConfigPath().string());
				const ConfigEditSession session(DependenciesFor(context, fixture.TempRoot()));
				const auto              result = session.Run({});
				ok &= Expect(replaced, "editor replaces temp file with a FIFO");
				ok &= Expect(result.status == ConfigEditStatus::kReadFailed,
				             "FIFO at the temp path is rejected without blocking");
				ok &= Expect(ReadFile(fixture.ConfigPath()) == kWorkflowOriginalContent,
				             "config stays unchanged after FIFO replacement");
			}

			return ok;
		}

		auto EditorExecutionFailures() -> bool {
			bool ok = true;
			{
				TestDirectoryFixture const fixture;
				TestContext                context;
				context.editor_result = EditorRunResult::kUnavailable;
				ScopedEnvironmentVariable const config_env("HOWDY_CONFIG",
				                                           fixture.ConfigPath().string());
				const ConfigEditSession session(DependenciesFor(context, fixture.TempRoot()));
				const auto result = session.Run({.context = &context, .editor_ready = EditorReady});
				ok &= Expect(result.status == ConfigEditStatus::kEditorUnavailable,
				             "editor unavailable launch report maps to unavailable status");
				ok &= Expect(!context.recorded_temp_path.empty() &&
				                 !fs::exists(context.recorded_temp_path),
				             "editor unavailable removes temp once");
			}

			{
				TestDirectoryFixture const fixture;
				TestContext                context;
				context.editor_result  = EditorRunResult::kLaunchFailed;
				context.edited_content = std::string(kWorkflowOriginalContent);
				const auto result =
				    RunConfig(DependenciesFor(context, fixture.TempRoot()), fixture.ConfigPath());
				ok &= Expect(result.exit_code == 1 &&
				                 result.output == "Editing config.ini\nFailed to launch editor\n",
				             "editor launch failure output exact");
				ok &= Expect(!context.recorded_temp_path.empty() &&
				                 !fs::exists(context.recorded_temp_path),
				             "launch failure removes temp once");
			}

			return ok;
		}

		auto UnsuccessfulEditorKeepsSavedEdits() -> bool {
			constexpr std::string_view failure =
			    "Editing config.ini\nEditor exited unsuccessfully; config not updated\n";
			constexpr std::string_view kept =
			    "Editing config.ini\nEditor did not report success; config not updated\n";
			bool ok = true;
			for (const auto editor_result :
			     {EditorRunResult::kExitedWithError, EditorRunResult::kKilledBySignal}) {
				{
					TestDirectoryFixture const fixture;
					TestContext                context;
					context.editor_result  = editor_result;
					context.edited_content = std::string(kWorkflowOriginalContent);
					const auto result      = RunConfig(DependenciesFor(context, fixture.TempRoot()),
					                                   fixture.ConfigPath());
					ok &= Expect(result.exit_code == 1 && result.output == failure,
					             "unsuccessful editor output exact");
					ok &= Expect(!context.recorded_temp_path.empty() &&
					                 !fs::exists(context.recorded_temp_path),
					             "unsuccessful editor removes an unchanged temp file");
				}
				for (const auto &saved : {
				         std::string(kEditedContent),
				         std::string("[core\n"),
				         std::string(howdy::native::kMaxConfigFileSize + 1, '#'),
				     }) {
					TestDirectoryFixture const fixture;
					TestContext                context;
					context.editor_result  = editor_result;
					context.edited_content = saved;
					const auto result      = RunConfig(DependenciesFor(context, fixture.TempRoot()),
					                                   fixture.ConfigPath());
					ok &= Expect(result.exit_code == 1 &&
					                 result.output ==
					                     std::string(kept) + "Copy that may hold edits was kept: " +
					                         context.recorded_temp_path.string() + "\n",
					             "unsuccessful editor says where the edit is: " + result.output);
					ok &= Expect(ReadFile(context.recorded_temp_path) == saved,
					             "unsuccessful editor keeps the saved edit");
					ok &= Expect(ReadFile(fixture.ConfigPath()) == kWorkflowOriginalContent,
					             "unsuccessful editor leaves the config unchanged");
					std::error_code ec;
					fs::remove(context.recorded_temp_path, ec);
				}
				{
					TestDirectoryFixture const fixture;
					TestContext                context;
					context.editor_result = editor_result;
					bool replaced         = false;
					context.on_editor     = [&replaced](const fs::path &temp_path) -> void {
						replaced =
						    unlink(temp_path.c_str()) == 0 && mkfifo(temp_path.c_str(), 0600) == 0;
					};
					const auto result = RunConfig(DependenciesFor(context, fixture.TempRoot()),
					                              fixture.ConfigPath());
					ok &= Expect(replaced, "unsuccessful editor replaces temp file with a FIFO");
					ok &= Expect(result.exit_code == 1 && result.output == failure &&
					                 !fs::exists(context.recorded_temp_path),
					             "unsuccessful editor keeps nothing it cannot trust");
				}
			}
			{
				// The editor ran, but its result was lost.
				TestDirectoryFixture const fixture;
				TestContext                context;
				context.editor_result = EditorRunResult::kResultLost;
				const auto result =
				    RunConfig(DependenciesFor(context, fixture.TempRoot()), fixture.ConfigPath());
				ok &= Expect(result.exit_code == 1 &&
				                 result.output.contains("Copy that may hold edits was kept: ") &&
				                 ReadFile(context.recorded_temp_path) == kEditedContent,
				             "editor whose result was lost keeps the saved edit: " + result.output);
				std::error_code ec;
				fs::remove(context.recorded_temp_path, ec);
			}
			{
				// An editor whose result was lost may still be running.
				TestDirectoryFixture const fixture;
				TestContext                context;
				context.editor_result  = EditorRunResult::kResultLost;
				context.edited_content = std::string(kWorkflowOriginalContent);
				const auto result =
				    RunConfig(DependenciesFor(context, fixture.TempRoot()), fixture.ConfigPath());
				ok &= Expect(result.exit_code == 1 &&
				                 result.output.contains("Copy that may hold edits was kept: ") &&
				                 fs::exists(context.recorded_temp_path),
				             "editor whose result was lost keeps even an unchanged copy");
				std::error_code ec;
				fs::remove(context.recorded_temp_path, ec);
			}
			return ok;
		}

		auto EditedFileReadFailures() -> bool {
			bool ok = true;
			{
				TestDirectoryFixture const fixture;
				TestContext                context;
				context.delete_temp_in_editor = true;
				const auto result =
				    RunConfig(DependenciesFor(context, fixture.TempRoot()), fixture.ConfigPath());
				ok &= Expect(result.exit_code == 1 && result.output ==
				                                          "Editing config.ini\nFailed to install "
				                                          "edited config\n",
				             "snapshot failure output exact");
			}
			{
				TestDirectoryFixture const fixture;
				TestContext                context;
				context.edited_content = std::string(howdy::native::kMaxConfigFileSize + 1, '#');
				const auto result =
				    RunConfig(DependenciesFor(context, fixture.TempRoot()), fixture.ConfigPath());
				ok &= Expect(result.exit_code == 1 &&
				                 result.output.contains("Edited config could not be read") &&
				                 result.output.contains(context.recorded_temp_path.string()),
				             "oversized edit reports why and where it was kept: " + result.output);
				ok &= Expect(ReadFile(context.recorded_temp_path) == context.edited_content,
				             "oversized edit keeps the user's temp file");
				ok &= Expect(ReadFile(fixture.ConfigPath()) == kWorkflowOriginalContent,
				             "oversized edit leaves the config unchanged");
				std::error_code ec;
				fs::remove(context.recorded_temp_path, ec);
			}
			return ok;
		}

		auto InvalidEditPreservesTempFile() -> bool {
			bool ok = true;
			for (const auto &[error_input, expected_prefix] :
			     std::array<std::pair<std::string, std::string>, 3>{
			         std::pair{"[core\n", "Editing config.ini\nEdited config is invalid and was "
					                      "not installed: "},
			         std::pair{"[video]\ntimeout = 0\n",
					           "Editing config.ini\nInvalid config value for timeout=\"0\": "
					           "expected integer range 1..300\nEdited config is invalid and was "
					           "not installed: "},
			         std::pair{"[video]\ndevice_path = /dev/video0\n  timeout = 12\n",
					           "Editing config.ini\nInvalid config value for device_path="},
			     }) {
				TestDirectoryFixture const fixture;
				TestContext                context;
				context.edited_content = error_input;
				const auto result =
				    RunConfig(DependenciesFor(context, fixture.TempRoot()), fixture.ConfigPath());
				ok &= Expect(result.exit_code == 1, "invalid edit exits with failure code");
				ok &=
				    Expect(result.output.starts_with(expected_prefix) &&
					           result.output.ends_with(context.recorded_temp_path.string() + "\n"),
					       "invalid edit reports validation error and recovery path");
				ok &= Expect(ReadFile(fixture.ConfigPath()) == kWorkflowOriginalContent,
				             "invalid edit leaves the original config unchanged");
				ok &= Expect(!context.recorded_temp_path.empty(), "temp path recorded");
				ok &= Expect(fs::exists(context.recorded_temp_path),
				             "invalid edit PRESERVES temp file");
				ok &= Expect(ReadFile(context.recorded_temp_path) == error_input,
				             "preserved temp file retains user edited content");
				std::error_code ec;
				fs::remove(context.recorded_temp_path, ec);
			}
			return ok;
		}

		auto InvalidConfigLeftAsItWasIsNoEdit() -> bool {
			bool ok = true;
			for (const auto &[invalid, detail] : {
			         std::pair{std::string(), ": Config is blank"},
			         std::pair{std::string(32, '\0'), ": Config contains a NUL byte"},
			         std::pair{std::string("[core\n"), ""},
			         std::pair{std::string("[video]\ntimeout = 0\n"),
					           ": Invalid config value for timeout=\"0\": expected integer range "
					           "1..300"},
			     }) {
				TestDirectoryFixture const fixture;
				TestContext                context;
				context.edited_content = invalid;
				ok &= Expect(WriteFile(fixture.ConfigPath(), invalid),
				             "write invalid config fixture");
				const auto result =
				    RunConfig(DependenciesFor(context, fixture.TempRoot()), fixture.ConfigPath());
				ok &=
				    Expect(result.exit_code == 1 &&
					           result.output == std::string("Editing config.ini\nNo config changes "
					                                        "made\nError: the config is invalid") +
					                                detail + "\n",
					       "invalid config left as it was is reported: " + result.output);
				ok &= Expect(!fs::exists(context.recorded_temp_path),
				             "invalid config left as it was leaves no copy");
			}
			for (const bool insecure : {false, true}) {
				// The session's status says which, not only its message.
				TestDirectoryFixture const fixture;
				TestContext                context;
				context.edited_content = std::string(kWorkflowOriginalContent);
				context.on_editor      = [&, insecure](const fs::path &) -> void {
					if (insecure) {
						ok &= Expect(chmod(fixture.ConfigPath().c_str(), 0666) == 0,
						             "make config insecure");
					} else {
						ok &= Expect(fs::remove(fixture.ConfigPath()), "remove config during edit");
					}
				};
				ScopedEnvironmentVariable const config_env("HOWDY_CONFIG",
				                                           fixture.ConfigPath().string());
				const ConfigEditSession session(DependenciesFor(context, fixture.TempRoot()));
				const auto              result = session.Run({});
				ok &= Expect(result.status == (insecure ? ConfigEditStatus::kSecurityCheckFailed
				                                        : ConfigEditStatus::kConfigUnreadable),
				             "unusable config left as it was has the matching status");
			}
			for (const auto &[damage, message] : {
			         std::pair{+[](const fs::path &path) -> void {
				                   Require(fs::remove(path), "remove config during edit");
			                   },
					           "No such file"},
			         std::pair{+[](const fs::path &path) -> void {
				                   Require(chmod(path.c_str(), 0666) == 0, "make config insecure");
			                   },
					           "must not be group-writable"},
			     }) {
				TestDirectoryFixture const fixture;
				TestContext                context;
				context.on_editor = [&, damage](const fs::path &) -> void {
					damage(fixture.ConfigPath());
				};
				const auto result =
				    RunConfig(DependenciesFor(context, fixture.TempRoot()), fixture.ConfigPath());
				ok &= Expect(result.exit_code == 1 && result.output.contains(message) &&
				                 !fs::exists(context.recorded_temp_path),
				             "config that became unusable is reported: " + result.output);
			}
			{
				TestDirectoryFixture const fixture;
				TestContext                context;
				context.on_editor = [&](const fs::path &) -> void {
					ok &= Expect(WriteFile(fixture.ConfigPath(), ""), "blank config during edit");
				};
				const auto result =
				    RunConfig(DependenciesFor(context, fixture.TempRoot()), fixture.ConfigPath());
				ok &= Expect(
				    result.exit_code == 1 &&
				        result.output.contains("Error: the config is invalid: Config is blank"),
				    "config that became invalid is reported: " + result.output);
			}
			for (const auto &original : {std::string(), std::string(kWorkflowOriginalContent)}) {
				// Someone else writes the config while the editor shows it unchanged.
				TestDirectoryFixture const fixture;
				TestContext                context;
				ok &= Expect(WriteFile(fixture.ConfigPath(), original), "write original config");
				context.on_editor = [&](const fs::path &) -> void {
					ok &= Expect(WriteFile(fixture.ConfigPath(), kEditedContent),
					             "change config during edit");
				};
				const auto result =
				    RunConfig(DependenciesFor(context, fixture.TempRoot()), fixture.ConfigPath());
				ok &= Expect(result.exit_code == 1 &&
				                 result.output ==
				                     "Editing config.ini\nConfig changed while editing; no "
				                     "edits were made\n" &&
				                 !fs::exists(context.recorded_temp_path),
				             "unchanged copy of a config that changed is reported and removed: " +
				                 result.output);
				ok &= Expect(ReadFile(fixture.ConfigPath()) == kEditedContent,
				             "unchanged copy leaves the concurrent config");
			}
			return ok;
		}

		auto DamagedConfigCanBeRepaired() -> bool {
			bool ok = true;
			for (const auto &damaged : {std::string(), std::string(32, '\0')}) {
				TestDirectoryFixture const fixture;
				TestContext                context;
				ok &= Expect(WriteFile(fixture.ConfigPath(), damaged), "write damaged config");
				const auto result =
				    RunConfig(DependenciesFor(context, fixture.TempRoot()), fixture.ConfigPath());
				ok &= Expect(result.exit_code == 0 &&
				                 ReadFile(fixture.ConfigPath()) == kEditedContent,
				             "damaged config opens and is repaired: " + result.output);
			}
			TestDirectoryFixture const fixture;
			TestContext                context;
			context.edited_content = std::string(32, '\0');
			const auto result =
			    RunConfig(DependenciesFor(context, fixture.TempRoot()), fixture.ConfigPath());
			ok &= Expect(result.exit_code == 1 &&
			                 result.output.starts_with("Editing config.ini\nConfig contains a NUL "
			                                           "byte\nEdited config is invalid"),
			             "damaged edit says why it was refused: " + result.output);
			ok &= Expect(ReadFile(fixture.ConfigPath()) == kWorkflowOriginalContent,
			             "damaged edit leaves the config unchanged");
			std::error_code ec;
			fs::remove(context.recorded_temp_path, ec);
			return ok;
		}

		auto SuccessfulAndUnchangedWorkflows() -> bool {
			bool ok = true;
			{
				TestDirectoryFixture const fixture;
				TestContext                context;
				const ConfigEditSession    session(DependenciesFor(context, fixture.TempRoot()));
				ScopedEnvironmentVariable const config_env("HOWDY_CONFIG",
				                                           fixture.ConfigPath().string());
				const auto result = session.Run({.context = &context, .editor_ready = EditorReady});
				ok &= Expect(result.status == ConfigEditStatus::kOk,
				             "direct dependencies session succeeds");
				ok &= Expect(result.error.empty() && !result.temp_path.empty() &&
				                 result.editor == context.editor,
				             "direct dependencies result matches success path");
				ok &= Expect(context.editor_calls == 1 && context.editor_ready_calls == 1,
				             "editor callbacks invoked once");
				ok &= Expect(!fs::exists(result.temp_path), "successful session removes temp file");
				ok &= Expect(ReadFile(fixture.ConfigPath()) == kEditedContent,
				             "successful session updates config file");
			}

			{
				TestDirectoryFixture const fixture;
				TestContext                context;
				context.edited_content = std::string(kWorkflowOriginalContent);
				const auto result =
				    RunConfig(DependenciesFor(context, fixture.TempRoot()), fixture.ConfigPath());
				ok &= Expect(result.exit_code == 0 &&
				                 result.output == "Editing config.ini\nNo config changes made\n",
				             "no-op output exact");
				ok &= Expect(!context.recorded_temp_path.empty() &&
				                 !fs::exists(context.recorded_temp_path),
				             "no-op removes temp once");
				ok &= Expect(ReadFile(fixture.ConfigPath()) == kWorkflowOriginalContent,
				             "no-op leaves config unchanged");
			}

			{
				TestDirectoryFixture fixture;
				TestContext          context;
				context.on_editor = [&](const fs::path &temp_path) -> void {
					ok &= Expect(WriteFile(fixture.ConfigPath(), kEditedContent),
					             "change config during edit");
					ok &= Expect(WriteFile(temp_path, "[core]\nother = 1\n"), "write stale edit");
				};
				const auto result =
				    RunConfig(DependenciesFor(context, fixture.TempRoot()), fixture.ConfigPath());
				ok &= Expect(!context.recorded_temp_path.empty(), "stale temp path recorded");
				ok &= Expect(result.exit_code == 1 &&
				                 result.output == "Editing config.ini\n"
				                                  "Config changed while editing; not installing "
				                                  "stale edited config\n"
				                                  "Edited config was kept: " +
				                                      context.recorded_temp_path.string() + "\n",
				             "stale output exact");
				ok &= Expect(fs::exists(context.recorded_temp_path) &&
				                 ReadFile(context.recorded_temp_path) == "[core]\nother = 1\n",
				             "stale keeps edited temp");
				ok &= Expect(ReadFile(fixture.ConfigPath()) == "[core]\ndisabled = true\n",
				             "stale leaves concurrent config");
				std::error_code ec;
				fs::remove(context.recorded_temp_path, ec);
			}

			{
				TestDirectoryFixture const fixture;
				TestContext                context;
				const auto                 result =
				    RunConfig(DependenciesFor(context, fixture.TempRoot()), fixture.ConfigPath());
				ok &= Expect(result.exit_code == 0 &&
				                 result.output == "Editing config.ini\nConfig updated\n",
				             "success output exact");
				ok &= Expect(!context.recorded_temp_path.empty() &&
				                 !fs::exists(context.recorded_temp_path),
				             "success removes temp once");
				ok &= Expect(ReadFile(fixture.ConfigPath()) == kEditedContent,
				             "success updates config file");
				ok &= Expect(context.editor_calls == 1, "editor invoked once");
				ok &=
				    Expect(context.recorded_editor == "nano", "editor preference passed to runner");
				ok &= Expect(context.recorded_user == "alice", "invoking user passed to runner");
			}
			return ok;
		}

	}  // namespace

	auto RunEditorOwnerChangeTest() -> bool {
		TestDirectoryFixture const fixture;
		TestContext                context;
		bool                       handed_over = false;
		context.on_editor                      = [&handed_over](const fs::path &temp_path) -> void {
			handed_over = WriteFile(temp_path, kEditedContent) &&
			              chown(temp_path.c_str(), geteuid() + 1, getegid()) == 0;
		};
		ScopedEnvironmentVariable const config_env("HOWDY_CONFIG", fixture.ConfigPath().string());
		const ConfigEditSession         session(DependenciesFor(context, fixture.TempRoot()));
		const auto                      result = session.Run({});
		bool ok = Expect(handed_over, "editor hands temp file to another uid");
		ok &= Expect(result.status == ConfigEditStatus::kReadFailed,
		             "edited temp file owned by another user is not read");
		ok &= Expect(ReadFile(fixture.ConfigPath()) == kWorkflowOriginalContent,
		             "config stays unchanged after owner mismatch");
		return ok;
	}

	auto RunConfigCliCallbackExceptionTest() -> bool {
		return StdoutRestoresAfterCallbackException();
	}

	auto RunConfigCliWorkflowTests() -> bool {
		bool ok = true;
		ok &= MissingDependenciesFailClosed();
		ok &= InvokingIdentityFailuresAbortEdit();
		ok &= EditorSelectionAndSecurityWorkflow();
		ok &= EditorExecutionFailures();
		ok &= UnsuccessfulEditorKeepsSavedEdits();
		ok &= EditedFileReadFailures();
		ok &= EditedTempOwnerIsChecked();
		ok &= InvalidEditPreservesTempFile();
		ok &= InvalidConfigLeftAsItWasIsNoEdit();
		ok &= DamagedConfigCanBeRepaired();
		ok &= SuccessfulAndUnchangedWorkflows();
		return ok;
	}

}  // namespace howdy::test::config_cli
