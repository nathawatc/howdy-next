#include "cli_test/config_cli_test_support.hpp"
#include "config/edit_session.hpp"
#include "config/workflow.hpp"
#include "config_file_testing/open_hooks.hpp"
#include "config_schema/config_limits.hpp"
#include "support/file_security/validation_root.hpp"
#include "support/invoking_user.hpp"
#include "test_support.hpp"
#include "validated_test_values.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <pwd.h>
#include <signal.h>
#include <stdlib.h>
#include <unistd.h>

#include <sys/stat.h>
#include <sys/types.h>

namespace howdy::test::config_cli {

	using howdy::test::Expect;
	using howdy::test::ReadFile;
	using howdy::test::WriteFile;

	namespace {

		constexpr std::string_view kIntegrationOriginalContent = "[core]\ndisabled = false\n";

		struct EditorPasswdFixture {
			uid_t       uid;
			gid_t       gid;
			std::string name;
		};

		auto CopyEditorPasswdFixture(const passwd *pwd) -> std::optional<EditorPasswdFixture> {
			if (pwd == nullptr || pwd->pw_name == nullptr ||
			    std::string_view(pwd->pw_name).empty()) {
				return std::nullopt;
			}
			return EditorPasswdFixture{
			    .uid  = pwd->pw_uid,
			    .gid  = pwd->pw_gid,
			    .name = pwd->pw_name,
			};
		}

		auto FindEditorPasswdFixture() -> std::optional<EditorPasswdFixture> {
			if (const auto current = CopyEditorPasswdFixture(getpwuid(getuid()));
			    current.has_value() && current->uid != 0) {
				return current;
			}

			std::optional<EditorPasswdFixture> fixture;
			setpwent();
			while (const passwd *pwd = getpwent()) {
				if (pwd->pw_uid == 0) {
					continue;
				}
				fixture = CopyEditorPasswdFixture(pwd);
				if (fixture.has_value()) {
					break;
				}
			}
			endpwent();
			return fixture;
		}

		auto SelectEditorWithoutWrapperIdentity() -> bool {
			ScopedEnvironmentVariable const editor_env("EDITOR", "nvim");
			ScopedEnvironmentVariable const sudo_user_env("SUDO_USER");
			ScopedEnvironmentVariable const sudo_uid_env("SUDO_UID");
			ScopedEnvironmentVariable const sudo_gid_env("SUDO_GID");
			ScopedEnvironmentVariable const doas_user_env("DOAS_USER");
			ScopedEnvironmentVariable const pkexec_uid_env("PKEXEC_UID");

			const auto identity = howdy::native::ResolveInvokingIdentity();
			const auto editor   = howdy::native::config_internal::SelectEditorPreference();
			return Expect(identity.status ==
			                      howdy::native::InvokingIdentityStatus::kNoWrapperIdentity &&
			                  !identity.user.has_value() && editor == "nvim",
			              "editor preference can be selected without wrapper identity");
		}

		auto EditorPreferenceSelection() -> bool {
			bool ok = true;

			{
				ScopedEnvironmentVariable const editor_env("EDITOR", "nvim");
				ok &= Expect(howdy::native::config_internal::SelectEditorPreference() == "nvim",
				             "bare EDITOR is accepted");
			}
			{
				ScopedEnvironmentVariable const editor_env("EDITOR", "/some/test/path/nvim");
				ok &= Expect(howdy::native::config_internal::SelectEditorPreference() ==
				                 "/some/test/path/nvim",
				             "absolute EDITOR path is accepted");
			}
			for (const std::string_view unsupported_editor : std::to_array<std::string_view>({
			         "",
			         "nvim -f",
			         ".",
			         "..",
			         "./",
			         "../",
			         "./nvim",
			         "bin/nvim",
			         "../nvim",
			         "/",
			         "/usr/bin/",
			         "/.",
			         "/..",
			         "/usr/bin/.",
			         "/usr/bin/..",
			     })) {
				ScopedEnvironmentVariable const editor_env("EDITOR", unsupported_editor);
				ok &= Expect(howdy::native::config_internal::SelectEditorPreference() == "micro",
				             "unsupported EDITOR falls back to default");
			}

			return ok;
		}

		class ScopedCurrentPath {
		public:
			explicit ScopedCurrentPath(const std::filesystem::path &target) {
				std::error_code ec;
				previous_ = std::filesystem::current_path(ec);
				if (!ec) {
					std::filesystem::current_path(target, ec);
					changed_ = !ec;
				}
			}

			~ScopedCurrentPath() {
				if (changed_) {
					std::error_code ec;
					std::filesystem::current_path(previous_, ec);
				}
			}

			ScopedCurrentPath(const ScopedCurrentPath &)                     = delete;
			auto operator=(const ScopedCurrentPath &) -> ScopedCurrentPath & = delete;
			ScopedCurrentPath(ScopedCurrentPath &&)                          = delete;
			auto operator=(ScopedCurrentPath &&) -> ScopedCurrentPath &      = delete;

			[[nodiscard]] auto Changed() const noexcept -> bool {
				return changed_;
			}

		private:
			std::filesystem::path previous_;
			bool                  changed_ = false;
		};

		auto PathSearchRejectsEmptyAndRelativeEntries() -> bool {
			namespace fs = std::filesystem;
			using howdy::native::config_internal::DefaultConfigEditDependencies;
			using howdy::native::config_internal::EditorRunResult;

			const std::string temp_template =
			    (fs::current_path() / "howdy-config-path-search-XXXXXX").string();
			std::vector<char> writable(temp_template.begin(), temp_template.end());
			writable.push_back('\0');
			const char *created = mkdtemp(writable.data());
			if (!Expect(created != nullptr, "path-search test creates temp directory")) {
				return false;
			}

			bool            ok         = true;
			const fs::path  temp_root  = created;
			const fs::path  cwd_dir    = temp_root / "cwd";
			const fs::path  rel_bin    = cwd_dir / "relbin";
			const fs::path  abs_bin    = temp_root / "abs-bin";
			const fs::path  custom_bin = temp_root / "custom-bin";
			const fs::path  empty_dir  = temp_root / "empty-bin";
			const fs::path  marker     = temp_root / "marker.txt";
			const fs::path  target     = temp_root / "target.ini";
			std::error_code ec;

			for (const auto &dir : {cwd_dir, rel_bin, abs_bin, custom_bin, empty_dir}) {
				fs::create_directories(dir, ec);
				ok &= Expect(!ec, "path-search test creates fixture directory");
				ec.clear();
			}
			ok &= Expect(WriteFile(target, kIntegrationOriginalContent),
			             "path-search test writes target config");

			const auto write_marker_editor = [&](const fs::path  &path,
			                                     std::string_view tag) -> bool {
				const std::string script =
				    "#!/bin/sh\nprintf '" + std::string(tag) + "\\n' > '" + marker.string() + "'\n";
				return WriteFile(path, script) && chmod(path.c_str(), 0755) == 0;
			};
			ok &= Expect(write_marker_editor(temp_root / "micro", "parent") &&
			                 write_marker_editor(cwd_dir / "micro", "cwd") &&
			                 write_marker_editor(rel_bin / "micro", "relbin") &&
			                 write_marker_editor(abs_bin / "micro", "abs") &&
			                 write_marker_editor(custom_bin / "custom", "custom"),
			             "path-search test writes parent, cwd, relbin, abs, and custom editors");

			std::optional<howdy::native::InvokingUser> invoking_user;
			if (geteuid() == 0) {
				const auto fixture = FindEditorPasswdFixture();
				if (!fixture) {
					return Expect(false, "root path-search test needs a non-root fixture account");
				}
				ScopedEnvironmentVariable const sudo_user("SUDO_USER", fixture->name);
				ScopedEnvironmentVariable const sudo_uid("SUDO_UID", std::to_string(fixture->uid));
				ScopedEnvironmentVariable const sudo_gid("SUDO_GID", std::to_string(fixture->gid));
				ScopedEnvironmentVariable const doas_user("DOAS_USER");
				ScopedEnvironmentVariable const pkexec_uid("PKEXEC_UID");
				auto                            identity = howdy::native::ResolveInvokingIdentity();
				if (!identity.user || chown(temp_root.c_str(), fixture->uid, fixture->gid) != 0) {
					return Expect(false, "root path-search test prepares the non-root fixture");
				}
				invoking_user = std::move(identity.user);
			}

			{
				const ScopedCurrentPath cwd_guard(cwd_dir);
				ok &= Expect(cwd_guard.Changed(), "path-search test switches to cwd fixture");

				struct PathCase {
					const char     *label;
					std::string     path_env;
					std::string     editor;
					EditorRunResult expected_result;
					std::string     expected_marker;
				};

				const auto cases = std::to_array<PathCase>({
				    {
				        .label           = "empty PATH never executes from CWD",
				        .path_env        = "",
				        .editor          = "micro",
				        .expected_result = EditorRunResult::kUnavailable,
				        .expected_marker = "",
				    },
				    {
				        .label           = "colon-only PATH never executes from CWD",
				        .path_env        = ":",
				        .editor          = "micro",
				        .expected_result = EditorRunResult::kUnavailable,
				        .expected_marker = "",
				    },
				    {
				        .label           = "double-colon PATH never executes from CWD",
				        .path_env        = "::",
				        .editor          = "micro",
				        .expected_result = EditorRunResult::kUnavailable,
				        .expected_marker = "",
				    },
				    {
				        .label           = "dot PATH never executes from CWD",
				        .path_env        = ".",
				        .editor          = "micro",
				        .expected_result = EditorRunResult::kUnavailable,
				        .expected_marker = "",
				    },
				    {
				        .label           = "parent-relative PATH never executes from parent dir",
				        .path_env        = "..",
				        .editor          = "micro",
				        .expected_result = EditorRunResult::kUnavailable,
				        .expected_marker = "",
				    },
				    {
				        .label           = "relative PATH segment never executes",
				        .path_env        = "relbin",
				        .editor          = "micro",
				        .expected_result = EditorRunResult::kUnavailable,
				        .expected_marker = "",
				    },
				    {
				        .label           = "dot-slash relative PATH segment never executes",
				        .path_env        = "./relbin",
				        .editor          = "micro",
				        .expected_result = EditorRunResult::kUnavailable,
				        .expected_marker = "",
				    },
				    {
				        .label           = "trailing empty PATH segment never executes from CWD",
				        .path_env        = empty_dir.string() + ":",
				        .editor          = "micro",
				        .expected_result = EditorRunResult::kUnavailable,
				        .expected_marker = "",
				    },
				    {
				        .label           = "leading empty PATH segment skips CWD for empty abs dir",
				        .path_env        = ":" + empty_dir.string(),
				        .editor          = "micro",
				        .expected_result = EditorRunResult::kUnavailable,
				        .expected_marker = "",
				    },
				    {
				        .label           = "leading empty PATH segment skips CWD to absolute dir",
				        .path_env        = ":" + abs_bin.string(),
				        .editor          = "micro",
				        .expected_result = EditorRunResult::kSucceeded,
				        .expected_marker = "abs\n",
				    },
				    {
				        .label           = "relative segments before absolute dir are skipped",
				        .path_env        = ".:..:relbin:./relbin::" + abs_bin.string(),
				        .editor          = "micro",
				        .expected_result = EditorRunResult::kSucceeded,
				        .expected_marker = "abs\n",
				    },
				    {
				        .label           = "empty editor string with empty PATH is unavailable",
				        .path_env        = "",
				        .editor          = "",
				        .expected_result = EditorRunResult::kUnavailable,
				        .expected_marker = "",
				    },
				    {
				        .label           = "empty editor string falls back when abs PATH has micro",
				        .path_env        = abs_bin.string(),
				        .editor          = "",
				        .expected_result = EditorRunResult::kSucceeded,
				        .expected_marker = "abs\n",
				    },
				    {
				        .label           = "dot-slash relative editor path is rejected directly",
				        .path_env        = "",
				        .editor          = "./micro",
				        .expected_result = EditorRunResult::kUnavailable,
				        .expected_marker = "",
				    },
				    {
				        .label           = "subdir relative editor path is rejected directly",
				        .path_env        = "",
				        .editor          = "relbin/micro",
				        .expected_result = EditorRunResult::kUnavailable,
				        .expected_marker = "",
				    },
				    {
				        .label           = "parent-relative editor path is rejected directly",
				        .path_env        = "",
				        .editor          = "../cwd/micro",
				        .expected_result = EditorRunResult::kUnavailable,
				        .expected_marker = "",
				    },
				    {
				        .label           = "dot bare editor is rejected directly",
				        .path_env        = empty_dir.string(),
				        .editor          = ".",
				        .expected_result = EditorRunResult::kUnavailable,
				        .expected_marker = "",
				    },
				    {
				        .label           = "dot-dot bare editor is rejected directly",
				        .path_env        = empty_dir.string(),
				        .editor          = "..",
				        .expected_result = EditorRunResult::kUnavailable,
				        .expected_marker = "",
				    },
				    {
				        .label           = "root path editor is rejected directly",
				        .path_env        = empty_dir.string(),
				        .editor          = "/",
				        .expected_result = EditorRunResult::kUnavailable,
				        .expected_marker = "",
				    },
				    {
				        .label           = "trailing-slash absolute editor is rejected directly",
				        .path_env        = empty_dir.string(),
				        .editor          = abs_bin.string() + "/",
				        .expected_result = EditorRunResult::kUnavailable,
				        .expected_marker = "",
				    },
				    {
				        .label           = "absolute dot-leaf editor is rejected directly",
				        .path_env        = empty_dir.string(),
				        .editor          = (abs_bin / ".").string(),
				        .expected_result = EditorRunResult::kUnavailable,
				        .expected_marker = "",
				    },
				    {
				        .label           = "absolute dot-dot-leaf editor is rejected directly",
				        .path_env        = empty_dir.string(),
				        .editor          = (abs_bin / "..").string(),
				        .expected_result = EditorRunResult::kUnavailable,
				        .expected_marker = "",
				    },
				    {
				        .label    = "embedded NUL in absolute editor path is rejected",
				        .path_env = empty_dir.string(),
				        .editor = (abs_bin / "micro").string() + std::string("\0x", std::size_t{2}),
				        .expected_result = EditorRunResult::kUnavailable,
				        .expected_marker = "",
				    },
				    {
				        .label           = "embedded NUL in bare editor name is rejected",
				        .path_env        = custom_bin.string(),
				        .editor          = std::string("custom\0x", std::size_t{8}),
				        .expected_result = EditorRunResult::kUnavailable,
				        .expected_marker = "",
				    },
				});

				const auto dependencies = DefaultConfigEditDependencies({temp_root});
				for (const auto &test_case : cases) {
					fs::remove(marker);
					ScopedEnvironmentVariable const path_guard("PATH", test_case.path_env);
					const auto                      result = dependencies.run_editor(
					    dependencies.context, test_case.editor,
					    howdy::test::RequireAbsoluteTestPath(target.native()), invoking_user);
					if (test_case.expected_marker.empty()) {
						ok &= Expect(result == test_case.expected_result &&
						                 !fs::exists(marker, ec) && !ec,
						             test_case.label);
					} else {
						ok &= Expect(result == test_case.expected_result &&
						                 ReadFile(marker) == test_case.expected_marker,
						             test_case.label);
					}
				}
			}

			fs::remove_all(temp_root, ec);
			return ok;
		}

		auto PathReportedAfter(const std::string &output, const std::string &prefix)
		    -> std::filesystem::path {
			const auto start = output.find(prefix);
			if (start == std::string::npos) {
				return {};
			}
			const auto path_start = start + prefix.size();
			const auto path_end   = output.find('\n', path_start);
			return output.substr(path_start, path_end - path_start);
		}

		// Runs an editor that saves an edit and then ends with the shell command `end`.
		template <typename RunConfig>
		auto ExpectSavedEditKept(const std::filesystem::path &editor_path, std::string_view end,
		                         RunConfig run_config) -> bool {
			const std::string script =
			    "#!/bin/sh\nprintf '[core]\\ndisabled = true\\n' > \"$1\"\n" + std::string(end) +
			    "\n";
			bool ok =
			    Expect(WriteFile(editor_path, script) && chmod(editor_path.c_str(), 0755) == 0,
				       "saving-editor fixture writes executable editor");
			const auto [exit_code, output] = run_config();
			const auto kept_path = PathReportedAfter(output, "Copy that may hold edits was kept: ");
			ok &= Expect(exit_code == 1 && ReadFile(kept_path) == "[core]\ndisabled = true\n",
			             "real editor that saved, then failed, keeps the edit: " + output);
			std::error_code error;
			std::filesystem::remove(kept_path, error);
			return ok;
		}

		// Runs an editor that saves an edit and then runs the shell commands `then`.
		template <typename RunConfig>
		auto ExpectEditInstalled(const std::filesystem::path &editor_path, std::string_view then,
		                         RunConfig run_config) -> bool {
			const std::string script =
			    "#!/bin/sh\nprintf '[core]\\ndisabled = true\\n' > \"$1\"\n" + std::string(then) +
			    "\n";
			const bool ok =
			    Expect(WriteFile(editor_path, script) && chmod(editor_path.c_str(), 0755) == 0,
				       "installing-editor fixture writes executable editor");
			const auto [exit_code, output] = run_config();
			return ok & Expect(exit_code == 0 && output == "Editing config.ini\nConfig updated\n",
			                   "editor that succeeded has its edit installed: " + output);
		}

		// A parent can leave SIGCHLD ignored across exec, where waitpid finds no child to report.
		template <typename RunConfig>
		auto ExpectIgnoredSigchldHarmless(const std::filesystem::path &editor_path,
		                                  RunConfig                    run_config) -> bool {
			auto *const previous = signal(SIGCHLD, SIG_IGN);
			Require(previous != SIG_ERR, "ignore SIGCHLD");
			const bool ok = ExpectEditInstalled(editor_path, "exit 0", run_config);
			return ok & Expect(signal(SIGCHLD, previous) == SIG_IGN,
			                   "config edit leaves the SIGCHLD disposition as it was");
		}

		// Ctrl-C in a line-mode editor reaches the whole foreground group: howdy stays, and the
		// editor gets to act on it, so neither signal may reach it ignored.
		template <typename RunConfig>
		auto ExpectInterruptLeftToEditor(const std::filesystem::path &editor_path,
		                                 RunConfig                    run_config) -> bool {
			auto *const previous_interrupt = signal(SIGINT, SIG_DFL);
			auto *const previous_quit      = signal(SIGQUIT, SIG_DFL);
			Require(previous_interrupt != SIG_ERR && previous_quit != SIG_ERR,
			        "prepare editor interrupt dispositions");
			bool ok = ExpectEditInstalled(
			    editor_path,
			    // Builtins only: PATH holds just the editors. bash ignores SIGQUIT by itself.
			    "kill -INT $PPID && kill -QUIT $PPID || exit 1\n"
			    "while read -r name value; do\n"
			    "[ \"$name\" = SigIgn: ] && ignored=$value\n"
			    "done < /proc/self/status\n"
			    "[ -n \"$ignored\" ] && [ $((0x$ignored & 2)) -eq 0 ]",
			    run_config);
			ok &= Expect(signal(SIGINT, previous_interrupt) == SIG_DFL,
			             "config edit restores SIGINT");
			ok &= Expect(signal(SIGQUIT, previous_quit) == SIG_DFL, "config edit restores SIGQUIT");
			return ok;
		}

		struct EditorPaths {
			std::filesystem::path selected;
			std::filesystem::path config;
		};

		template <typename RunConfig>
		auto ExpectEditorWithoutWrapper(ScopedEnvironmentVariable &editor_env,
		                                const std::string &preference, std::string_view expected,
		                                const EditorPaths &paths, RunConfig run_config) -> bool {
			editor_env.Set(preference);
			const auto result = run_config();
			if (geteuid() == 0) {
				return Expect(result.first == 1 &&
				                  result.second.contains("Failed to launch editor") &&
				                  std::filesystem::file_size(paths.selected) == 0 &&
				                  ReadFile(paths.config) == kIntegrationOriginalContent,
				              "root without an invoking identity cannot exec an editor");
			}
			return Expect(result.first == 0 &&
			                  result.second == "Editing config.ini\nConfig updated\n" &&
			                  ReadFile(paths.selected) == expected,
			              "an unelevated caller can run its editor without wrapper identity");
		}

		enum class EditorCase : std::uint8_t {
			kFallback,
			kInterrupt,
		};

		auto EditorExecution(EditorCase scenario) -> bool {
			namespace fs = std::filesystem;

			const auto editor_fixture = FindEditorPasswdFixture();
			if (!editor_fixture.has_value()) {
				return Expect(false, "fallback integration finds non-root editor fixture");
			}
			const auto &editor_identity = *editor_fixture;

			const std::string temp_template =
			    (fs::current_path() / "howdy-config-editor-fallback-XXXXXX").string();
			std::vector<char> writable_template(temp_template.begin(), temp_template.end());
			writable_template.push_back('\0');
			const char *created_path = mkdtemp(writable_template.data());
			if (!Expect(created_path != nullptr, "fallback integration creates temp directory")) {
				return false;
			}

			bool              ok             = true;
			const fs::path    temp_root      = created_path;
			const fs::path    config_path    = temp_root / "config.ini";
			const fs::path    editor_bin     = temp_root / "bin";
			const fs::path    micro_path     = editor_bin / "micro";
			const fs::path    nano_path      = editor_bin / "nano";
			const fs::path    vi_path        = editor_bin / "vi";
			const fs::path    nvim_path      = editor_bin / "nvim";
			const fs::path    absolute_path  = temp_root / "editor";
			const fs::path    malformed_path = editor_bin / "malformed-editor";
			const fs::path    selected_path  = temp_root / "selected-editor";
			const fs::path    shell_marker   = temp_root / "shell-executed";
			const std::string original       = "[core]\ndisabled = false\n";
			std::error_code   error;

			if (editor_identity.uid != getuid()) {
				ok &= Expect(chmod(temp_root.c_str(), 0755) == 0,
				             "fallback integration exposes temp directory");
			}
			ok &= Expect(fs::create_directory(editor_bin, error) && !error,
			             "fallback integration creates editor PATH directory");
			ok &= Expect(chmod(editor_bin.c_str(), 0755) == 0,
			             "fallback integration exposes editor PATH directory");
			ok &= Expect(WriteFile(config_path, original) && chmod(config_path.c_str(), 0600) == 0,
			             "fallback integration writes secure config");
			ok &= Expect(WriteFile(selected_path, {}) && chmod(selected_path.c_str(), 0600) == 0,
			             "fallback integration creates selection log");
			if (editor_identity.uid != getuid()) {
				ok &= Expect(
				    chown(selected_path.c_str(), editor_identity.uid, editor_identity.gid) == 0,
				    "fallback integration assigns selection log");
			}

			auto const write_editor = [&](const fs::path &path, std::string_view name) -> bool {
				const std::string script = "#!/bin/sh\nprintf '" + std::string(name) +
				                           "\\n' > \"$HOWDY_TEST_SELECTED_EDITOR\"\nprintf "
				                           "'[core]\\ndisabled = true\\n' > \"$1\"\n";
				return WriteFile(path, script) && chmod(path.c_str(), 0755) == 0;
			};

			const std::string               path_value = editor_bin.string();
			ScopedEnvironmentVariable       editor_env("EDITOR");
			ScopedEnvironmentVariable const path_env("PATH", path_value);
			ScopedEnvironmentVariable const config_env("HOWDY_CONFIG", config_path.string());
			ScopedEnvironmentVariable const selected_env("HOWDY_TEST_SELECTED_EDITOR",
			                                             selected_path.string());
			ScopedEnvironmentVariable const marker_env("HOWDY_TEST_SHELL_MARKER",
			                                           shell_marker.string());
			const std::string               invoking_name = editor_identity.name;
			ScopedEnvironmentVariable       sudo_user_env("SUDO_USER", invoking_name);
			ScopedEnvironmentVariable sudo_uid_env("SUDO_UID", std::to_string(editor_identity.uid));
			ScopedEnvironmentVariable sudo_gid_env("SUDO_GID", std::to_string(editor_identity.gid));
			ScopedEnvironmentVariable doas_user_env("DOAS_USER");
			ScopedEnvironmentVariable pkexec_uid_env("PKEXEC_UID");

			auto run_config = [&] -> std::pair<int, std::string> {
				if (!WriteFile(config_path, original) || chmod(config_path.c_str(), 0600) != 0 ||
				    !WriteFile(selected_path, {})) {
					return {1, {}};
				}

				std::ostringstream const output;
				int                      exit_code = 0;
				{
					StreamRedirect const stdout_guard(std::cout, output.rdbuf());
					howdy::native::file_security_internal::ValidationRoot const validation_root{
					    temp_root,
					};
					exit_code = howdy::native::config_internal::ConfigMainWithDependencies(
					    {}, howdy::native::config_internal::DefaultConfigEditDependencies(
					            validation_root));
				}
				return {exit_code, output.str()};
			};

			if (scenario == EditorCase::kInterrupt) {
				ok &= ExpectInterruptLeftToEditor(micro_path, run_config);
				fs::remove_all(temp_root);
				return ok;
			}

			ok &= Expect(write_editor(micro_path, "micro"), "fallback integration writes micro");
			ok &= Expect(write_editor(nano_path, "nano"), "fallback integration writes nano");
			ok &= Expect(write_editor(vi_path, "vi"), "fallback integration writes vi");
			ok &= Expect(write_editor(nvim_path, "nvim"), "direct-root integration writes nvim");
			ok &= Expect(write_editor(absolute_path, "absolute"),
			             "direct-root integration writes absolute editor");
			ok &= Expect(WriteFile(malformed_path, ": > \"$HOWDY_TEST_SHELL_MARKER\"\n") &&
			                 chmod(malformed_path.c_str(), 0755) == 0,
			             "fallback integration writes malformed editor");

			auto const expect_editor = [&](const std::string &preference, std::string_view expected,
			                               std::string_view message) -> void {
				if (preference.empty()) {
					editor_env.Unset();
				} else {
					editor_env.Set(preference);
				}
				const auto result = run_config();
				ok &= Expect(result.first == 0, message);
				ok &= Expect(result.second == "Editing config.ini\nConfig updated\n", message);
				ok &= Expect(ReadFile(selected_path) == expected, message);
			};

			ok &= Expect(fs::remove(micro_path), "remove micro for nano fallback");
			expect_editor({}, "nano\n", "fallback selects nano when micro is unavailable");
			expect_editor("does-not-exist", "nano\n", "unavailable EDITOR falls back to nano");
			expect_editor(nano_path.string(), "nano\n", "absolute EDITOR executes directly");

			ok &= Expect(fs::remove(nano_path), "remove nano for vi fallback");
			expect_editor({}, "vi\n", "fallback selects vi after micro and nano");

			ok &= Expect(write_editor(micro_path, "micro"), "fallback integration restores micro");
			ok &= Expect(write_editor(nano_path, "nano"), "fallback integration restores nano");
			expect_editor({}, "micro\n", "fallback order prefers micro");

			fs::remove(shell_marker);
			expect_editor("sh -c touch " + shell_marker.string(), "micro\n",
			              "command-line EDITOR falls back without shell execution");
			ok &= Expect(!fs::exists(shell_marker, error) && !error,
			             "command-line EDITOR cannot execute shell syntax");
			expect_editor("malformed-editor", "micro\n",
			              "malformed EDITOR falls back without implicit shell execution");
			ok &= Expect(!fs::exists(shell_marker, error) && !error,
			             "malformed EDITOR cannot trigger shell execution");

			editor_env.Unset();
			for (const auto &editor_path : {micro_path, nano_path, vi_path}) {
				error.clear();
				ok &= Expect(fs::remove(editor_path, error) && !error,
				             "no-editor fixture removes fallback candidate");
			}
			const auto unavailable_result = run_config();
			ok &= Expect(unavailable_result.first == 1 &&
			                 unavailable_result.second.contains("No suitable text editor found") &&
			                 !unavailable_result.second.contains("Editor exited unsuccessfully"),
			             "no usable editor reports editor unavailable");

			ok &= Expect(WriteFile(micro_path, "#!/bin/sh\nexit 127\n") &&
			                 chmod(micro_path.c_str(), 0755) == 0,
			             "exit-127 fixture writes executable editor");
			const auto exit_127_result = run_config();
			ok &= Expect(
			    exit_127_result.first == 1 &&
			        exit_127_result.second ==
			            "Editing config.ini\nEditor exited unsuccessfully; config not updated\n",
			    "real editor exit 127 reports editor failure");

			ok &= Expect(WriteFile(micro_path, "#!/bin/sh\nkill -TERM $$\n") &&
			                 chmod(micro_path.c_str(), 0755) == 0,
			             "killed-editor fixture writes executable editor");
			const auto killed_result = run_config();
			ok &= Expect(
			    killed_result.first == 1 &&
			        killed_result.second ==
			            "Editing config.ini\nEditor exited unsuccessfully; config not updated\n",
			    "real editor killed by a signal reports editor failure");

			// nano, the fallback after micro, exits with an error when a signal ends it.
			ok &= ExpectSavedEditKept(micro_path, "kill -KILL $$", run_config);
			ok &= ExpectSavedEditKept(micro_path, "exit 1", run_config);
			ok &= Expect(ReadFile(config_path) == original,
			             "real editor that failed leaves the config unchanged");
			ok &= ExpectIgnoredSigchldHarmless(micro_path, run_config);

			sudo_user_env.Unset();
			sudo_uid_env.Unset();
			sudo_gid_env.Unset();
			doas_user_env.Unset();
			pkexec_uid_env.Unset();
			ok &= ExpectEditorWithoutWrapper(editor_env, "nvim", "nvim\n",
			                                 {.selected = selected_path, .config = config_path},
			                                 run_config);
			ok &= ExpectEditorWithoutWrapper(editor_env, absolute_path.string(), "absolute\n",
			                                 {.selected = selected_path, .config = config_path},
			                                 run_config);

			fs::remove_all(temp_root, error);
			return ok;
		}

		auto BoundaryAwareEntrypointPreservesInvalidEdit() -> bool {
			namespace fs              = std::filesystem;
			const auto editor_fixture = FindEditorPasswdFixture();
			if (!editor_fixture.has_value()) {
				return Expect(false, "integration finds non-root editor fixture");
			}
			const auto &editor_identity = *editor_fixture;

			const std::string temp_template =
			    (fs::current_path() / "howdy-config-cli-integration-XXXXXX").string();
			std::vector<char> writable_template(temp_template.begin(), temp_template.end());
			writable_template.push_back('\0');
			const char *created_path = mkdtemp(writable_template.data());
			if (!Expect(created_path != nullptr, "integration creates temp directory")) {
				return false;
			}

			bool            ok              = true;
			const fs::path  temp_root       = created_path;
			const fs::path  config_path     = temp_root / "config.ini";
			const fs::path  editor_bin      = temp_root / "bin";
			const fs::path  editor_path     = editor_bin / "fake-editor";
			const fs::path  credential_path = temp_root / "editor-credentials";
			std::error_code error;
			if (editor_identity.uid != getuid()) {
				ok &= Expect(chmod(temp_root.c_str(), 0755) == 0,
				             "integration exposes editor fixture directory");
			}
			ok &= Expect(fs::create_directory(editor_bin, error) && !error,
			             "integration creates editor PATH directory");
			ok &= Expect(chmod(editor_bin.c_str(), 0755) == 0,
			             "integration exposes editor PATH directory");
			ok &= Expect(WriteFile(config_path, kIntegrationOriginalContent),
			             "integration writes config baseline");
			ok &= Expect(chmod(config_path.c_str(), 0600) == 0, "integration secures config file");
			ok &=
			    Expect(WriteFile(editor_path,
				                 "#!/bin/sh\nprintf '%s:%s:%s:%s\\n' \"$(id -u)\" \"$(id -ru)\" "
				                 "\"$(id -g)\" \"$(id -rg)\" > \"$HOWDY_TEST_EDITOR_CREDENTIALS\"\n"
				                 "printf '[core\\n' > \"$1\"\n"),
				       "integration writes fake editor");
			ok &= Expect(chmod(editor_path.c_str(), 0755) == 0,
			             "integration makes fake editor executable");
			ok &= Expect(WriteFile(credential_path, {}), "integration creates credential log");
			ok &= Expect(chmod(credential_path.c_str(), 0600) == 0,
			             "integration secures credential log");
			if (editor_identity.uid != getuid()) {
				ok &= Expect(
				    chown(credential_path.c_str(), editor_identity.uid, editor_identity.gid) == 0,
				    "integration assigns credential log to editor fixture");
			}

			ScopedEnvironmentVariable const editor_env("EDITOR", "fake-editor");
			const char                     *inherited_path = std::getenv("PATH");
			const std::string               editor_path_value =
			    editor_bin.string() +
			    (inherited_path == nullptr ? "" : ":" + std::string(inherited_path));
			ScopedEnvironmentVariable const path_env("PATH", editor_path_value);
			ScopedEnvironmentVariable const config_env("HOWDY_CONFIG", config_path.string());
			const std::string               invoking_name = editor_identity.name;
			const auto                      invoking_uid  = editor_identity.uid;
			const auto                      invoking_gid  = editor_identity.gid;
			ScopedEnvironmentVariable const sudo_user_env("SUDO_USER", invoking_name);
			ScopedEnvironmentVariable const sudo_uid_env("SUDO_UID", std::to_string(invoking_uid));
			ScopedEnvironmentVariable const sudo_gid_env("SUDO_GID", std::to_string(invoking_gid));
			ScopedEnvironmentVariable const doas_user_env("DOAS_USER");
			ScopedEnvironmentVariable const pkexec_uid_env("PKEXEC_UID");
			ScopedEnvironmentVariable const credential_env("HOWDY_TEST_EDITOR_CREDENTIALS",
			                                               credential_path.string());

			std::ostringstream const output;
			int                      exit_code = 0;
			{
				StreamRedirect const stdout_guard(std::cout, output.rdbuf());
				howdy::native::file_security_internal::ValidationRoot const validation_root{
				    temp_root,
				};
				exit_code = howdy::native::config_internal::ConfigMainWithDependencies(
				    {},
				    howdy::native::config_internal::DefaultConfigEditDependencies(validation_root));
			}

			constexpr std::string_view recovery_prefix =
			    "Edited config is invalid and was not installed: ";
			const auto reported_temp_path =
			    PathReportedAfter(output.str(), std::string(recovery_prefix));
			ok &= Expect(exit_code == 1, "integration aborts invalid edit");
			ok &= Expect(output.str() == "Editing config.ini\n" + std::string(recovery_prefix) +
			                                 reported_temp_path.string() + "\n",
			             "integration output exact");
			ok &= Expect(!reported_temp_path.empty(), "integration reports recovery path");
			ok &= Expect(fs::exists(reported_temp_path, error) && !error,
			             "integration preserves invalid temp file");
			ok &= Expect(ReadFile(reported_temp_path) == "[core\n",
			             "integration keeps malformed content");
			ok &= Expect(ReadFile(credential_path) == std::to_string(invoking_uid) + ":" +
			                                              std::to_string(invoking_uid) + ":" +
			                                              std::to_string(invoking_gid) + ":" +
			                                              std::to_string(invoking_gid) + "\n",
			             "editor runs with validated invoking credentials");
			fs::remove(reported_temp_path, error);
			fs::remove_all(temp_root, error);
			return ok;
		}

		auto ProductionConfigReadsAreBounded() -> bool {
			namespace fs = std::filesystem;

			bool       ok        = true;
			const auto temp_root = fs::current_path() / "howdy-config-cli-size-test";
			fs::create_directory(temp_root);
			ok &= Expect(chmod(temp_root.c_str(), 0700) == 0, "secure size test boundary");
			howdy::native::file_security_internal::ValidationRoot const validation_root{temp_root};
			const fs::path    source_path = temp_root / "config.ini";
			const std::string at_limit(howdy::native::kMaxConfigFileSize, 'x');
			const std::string over_limit(howdy::native::kMaxConfigFileSize + 1, 'x');
			std::error_code   error;

			ok &= Expect(WriteFile(source_path, at_limit) && chmod(source_path.c_str(), 0600) == 0,
			             "write source config at size limit");
			const auto copy = howdy::native::config_internal::CreateTempConfigCopy(
			    howdy::test::RequireAbsoluteTestPath(source_path.native()), std::nullopt,
			    validation_root);
			ok &= Expect(copy.has_value() && copy->original_content == at_limit,
			             "source config exactly at size limit is copied");
			if (copy.has_value()) {
				using howdy::native::config_internal::ReadTempConfigSnapshot;
				using howdy::native::config_internal::TempConfigReadStatus;
				std::string snapshot;
				ok &= Expect(ReadTempConfigSnapshot(copy->path, geteuid(), &snapshot) ==
				                     TempConfigReadStatus::kOk &&
				                 snapshot == at_limit,
				             "edited temp config exactly at size limit is read");
				ok &= Expect(ReadTempConfigSnapshot(copy->path, geteuid() + 1, &snapshot) ==
				                 TempConfigReadStatus::kUntrusted,
				             "edited temp config owned by another user is rejected");
				ok &= Expect(WriteFile(copy->path.Path(), over_limit),
				             "write oversized edited temp config");
				ok &= Expect(ReadTempConfigSnapshot(copy->path, geteuid(), &snapshot) ==
				                 TempConfigReadStatus::kUnreadable,
				             "oversized edited temp config is rejected");

				ok &= Expect(fs::remove(copy->path.Path()),
				             "remove edited config before missing-file check");
				ok &= Expect(ReadTempConfigSnapshot(copy->path, geteuid(), &snapshot) ==
				                 TempConfigReadStatus::kUntrusted,
				             "missing edited temp config is untrusted");
			}

			ok &= Expect(WriteFile(source_path, over_limit), "write oversized source config");
			ok &= Expect(!howdy::native::config_internal::CreateTempConfigCopy(
			                 howdy::test::RequireAbsoluteTestPath(source_path.native()),
			                 std::nullopt, validation_root),
			             "oversized source config is rejected before temp copy");
			fs::remove_all(temp_root, error);
			return ok;
		}

		auto ProductionEditReadsAreDescriptorBound() -> bool {
			namespace fs = std::filesystem;

			const auto temp_template   = fs::current_path() / "howdy-config-cli-identity-XXXXXX";
			const auto template_string = temp_template.string();
			std::vector<char> writable(template_string.begin(), template_string.end());
			writable.push_back('\0');
			const char *created_path = mkdtemp(writable.data());
			if (!Expect(created_path != nullptr, "create edit identity temp directory")) {
				return false;
			}

			bool              ok = true;
			const fs::path    temp_root(created_path);
			const fs::path    config_path = temp_root / "config.ini";
			const fs::path    backup_path = temp_root / "config-backup.ini";
			const std::string original    = "[core]\ndisabled = false\n";
			howdy::native::file_security_internal::ValidationRoot const validation_root{temp_root};
			std::error_code                                             error;

			auto const write_secure_config = [&] -> bool {
				return WriteFile(config_path, original) && chmod(config_path.c_str(), 0644) == 0;
			};
			auto replace_with_symlink = [&] -> bool {
				return rename(config_path.c_str(), backup_path.c_str()) == 0 &&
				       symlink("/dev/null", config_path.c_str()) == 0;
			};

			ok &= Expect(write_secure_config(), "write edit identity source config");
			{
				bool                                                  replacement_ok = false;
				const howdy::native::config_file_testing::ScopedHooks hooks([&] -> void {
					replacement_ok = replace_with_symlink();
				});

				const auto copy = howdy::native::config_internal::CreateTempConfigCopy(
				    howdy::test::RequireAbsoluteTestPath(config_path.native()), std::nullopt,
				    validation_root);
				ok &= Expect(replacement_ok, "create_temp_copy hook replaces source pathname");
				ok &= Expect(copy.has_value() && copy->original_content == original,
				             "create_temp_copy consumes opened config descriptor");
				if (copy.has_value()) {
					fs::remove(copy->path.Path(), error);
				}
			}
			fs::remove(config_path, error);
			fs::remove(backup_path, error);

			ok &= Expect(write_secure_config(), "restore edit identity source config");
			{
				bool                                                  replacement_ok = false;
				const howdy::native::config_file_testing::ScopedHooks hooks([&] -> void {
					replacement_ok = replace_with_symlink();
				});

				const auto current = howdy::native::config_internal::ReadCurrentConfig(
				    howdy::test::RequireAbsoluteTestPath(config_path.native()), validation_root);
				ok &= Expect(replacement_ok && current == original,
				             "read_current_config consumes opened config descriptor");
			}
			fs::remove(config_path, error);
			fs::remove(backup_path, error);

			// Another writer renames a new config over the one just opened.
			ok &= Expect(write_secure_config(), "restore config before a concurrent write");
			{
				bool                                                  replaced = false;
				const howdy::native::config_file_testing::ScopedHooks hooks([&] -> void {
					if (!std::exchange(replaced, true)) {
						const auto next = temp_root / "next.ini";
						ok &= Expect(WriteFile(next, kIntegrationOriginalContent) &&
						                 chmod(next.c_str(), 0644) == 0 &&
						                 rename(next.c_str(), config_path.c_str()) == 0,
						             "replace the opened config");
					}
				});

				const auto current = howdy::native::config_internal::ReadCurrentConfig(
				    howdy::test::RequireAbsoluteTestPath(config_path.native()), validation_root);
				ok &= Expect(replaced && current.has_value(),
				             "config replaced during the read is read again: " +
				                 (current.has_value() ? *current : current.error().message));
			}

			fs::remove_all(temp_root, error);
			return ok;
		}

	}  // namespace

	auto RunEditorSignalTest() -> bool {
		return EditorExecution(EditorCase::kInterrupt);
	}

	auto RunUnreadableEditTest() -> bool {
		using native::config_internal::ReadTempConfigSnapshot;
		using native::config_internal::TempConfigReadStatus;
		auto root = (std::filesystem::current_path() / "howdy-config-permissions-XXXXXX").string();
		Require(mkdtemp(root.data()) != nullptr, "create edited config fixture directory");
		const TemporaryDirectory temp_guard(root);
		const auto path = RequireAbsoluteTestPath((temp_guard.Path() / "edit.ini").native());
		Require(WriteFile(path.Path(), kIntegrationOriginalContent),
		        "write readable edited config");
		std::string snapshot;
		bool        ok = Expect(ReadTempConfigSnapshot(path, geteuid(), &snapshot) ==
		                                TempConfigReadStatus::kOk &&
		                            snapshot == kIntegrationOriginalContent,
		                        "read edit before removing permissions");
		ok &= Expect(chmod(path.Path().c_str(), 0) == 0, "make edited config unreadable");
		ok &= Expect(ReadTempConfigSnapshot(path, geteuid(), &snapshot) ==
		                 TempConfigReadStatus::kUnreadable,
		             "edited temp config that cannot be opened is not untrusted");
		return ok;
	}

	auto RunConfigCliIntegrationTests() -> bool {
		bool ok = true;
		ok &= SelectEditorWithoutWrapperIdentity();
		ok &= EditorPreferenceSelection();
		ok &= PathSearchRejectsEmptyAndRelativeEntries();
		ok &= BoundaryAwareEntrypointPreservesInvalidEdit();
		ok &= EditorExecution(EditorCase::kFallback);
		ok &= ProductionConfigReadsAreBounded();
		ok &= ProductionEditReadsAreDescriptorBound();
		return ok;
	}

}  // namespace howdy::test::config_cli
