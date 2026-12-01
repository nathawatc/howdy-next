#include "base/absolute_path.hpp"
#include "support/child_process.hpp"
#include "support/credentials.hpp"
#include "support/eintr.hpp"
#include "support/environment.hpp"
#include "support/invoking_user.hpp"
#include "support/invoking_user_env.hpp"
#include "support/privilege_drop.hpp"
#include "support/scoped_fd.hpp"
#include "syscalls/internal.hpp"

#include <array>
#include <cerrno>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <signal.h>
#include <stdlib.h>
#include <unistd.h>

#include <sys/types.h>

namespace howdy::native {

	// Allow only a single bare command name or an absolute executable path (never whitespace,
	// embedded NUL, relative paths, trailing slashes, or '.'/'..' directory leaves).
	auto IsSupportedEditorPreference(std::string_view editor) noexcept -> bool {
		if (editor.empty() || editor.contains('\0') ||
		    editor.find_first_of(" \t\n\r\v\f") != std::string_view::npos) {
			return false;
		}
		const auto last_slash = editor.rfind('/');
		if (last_slash != std::string_view::npos && !editor.starts_with('/')) {
			return false;
		}
		const std::string_view leaf =
		    last_slash == std::string_view::npos ? editor : editor.substr(last_slash + 1);
		return !leaf.empty() && leaf != "." && leaf != "..";
	}

	namespace {

		enum class EditorLaunchReport : unsigned char {
			kUnavailable = 1,
			kLaunchFailed,
		};

		auto IsEditorUnavailableError(int error) -> bool {
			switch (error) {
				case EACCES:
				case EISDIR:
				case ELOOP:
				case ENAMETOOLONG:
				case ENOENT:
				case ENOEXEC:
				case ENOTDIR:
					return true;
				default:
					return false;
			}
		}

		auto ExecCandidate(const std::string &editor, const AbsolutePath &temp_path) -> int {
			if (!IsSupportedEditorPreference(editor)) {
				return ENOENT;
			}
			std::string           editor_arg = editor;
			std::string           path_arg   = temp_path.Path().string();
			std::array<char *, 3> exec_argv  = {editor_arg.data(), path_arg.data(), nullptr};

			// execvp may invoke /bin/sh for ENOEXEC. Search with execv so editor execution stays
			// direct. IsSupportedEditorPreference guarantees any path with '/' is absolute.
			if (editor.contains('/')) {
				execv(editor.c_str(), exec_argv.data());
				return errno;
			}

			std::vector<char> default_path;
			std::string_view  search_path;
			const auto        path = howdy::native::environment::GetEnv("PATH");
			if (path) {
				search_path = *path;
			} else {
				const auto path_size = confstr(_CS_PATH, nullptr, 0);
				if (path_size == 0) {
					return ENOENT;
				}
				default_path.resize(path_size);
				const auto written = confstr(_CS_PATH, default_path.data(), default_path.size());
				if (written == 0 || written > default_path.size()) {
					return ENOENT;
				}
				search_path = std::string_view(default_path.data(), written - 1);
			}

			int         last_error = ENOENT;
			std::size_t start      = 0;
			while (true) {
				const auto end       = search_path.find(':', start);
				const auto directory = search_path.substr(
				    start, end == std::string_view::npos ? std::string_view::npos : end - start);

				// Ignore empty and relative PATH segments so an editor is never executed from the
				// current working directory (e.g. PATH="" or leading/trailing ':').
				if (!directory.empty() && directory.starts_with('/')) {
					std::string candidate;
					candidate.reserve(directory.size() + 1 + editor.size());
					candidate.append(directory);
					candidate.push_back('/');
					candidate.append(editor);

					execv(candidate.c_str(), exec_argv.data());
					const int error = errno;
					if (!IsEditorUnavailableError(error)) {
						return error;
					}
					if (error == EACCES) {
						last_error = EACCES;
					}
				}

				if (end == std::string_view::npos) {
					break;
				}
				start = end + 1;
			}

			return last_error;
		}

		[[noreturn]] auto ReportEditorLaunch(int report_fd, EditorLaunchReport report,
		                                     int exit_code) -> void {
			const auto                     report_byte = static_cast<unsigned char>(report);
			[[maybe_unused]] const ssize_t written = howdy::native::RetryOnEintr([&] -> ssize_t {
				return write(report_fd, &report_byte, sizeof(report_byte));
			});
			_exit(exit_code);
		}

		auto TryEditor(const std::string &editor, const AbsolutePath &temp_path,
		               const PermanentlyDroppedPrivileges &proof, int report_fd) -> void {
			if (!proof.Check() || !IsEditorUnavailableError(ExecCandidate(editor, temp_path))) {
				ReportEditorLaunch(report_fd, EditorLaunchReport::kLaunchFailed, 126);
			}
		}

		[[noreturn]] auto RunChildAsUser(const PermanentlyDroppedPrivileges &proof,
		                                 const ForegroundEditorCommand &command, int report_fd)
		    -> void {
			TryEditor(command.preference, command.edit_path, proof, report_fd);
			for (const char *fallback : command.fallbacks) {
				if (fallback != nullptr && command.preference != fallback) {
					TryEditor(fallback, command.edit_path, proof, report_fd);
				}
			}
			ReportEditorLaunch(report_fd, EditorLaunchReport::kUnavailable, 127);
		}

		[[noreturn]] auto StartEditor(const ForegroundEditorCommand     &command,
		                              const std::optional<InvokingUser> &invoking_user,
		                              int                                report_fd) -> void {
			auto proof = !invoking_user || credentials::EffectiveUid() != 0
			                 ? ConfirmUnprivilegedProcess()
			                 : DropPrivilegesPermanently(*invoking_user);
			if (!proof || (invoking_user && credentials::EffectiveUid() != invoking_user->Uid())) {
				ReportEditorLaunch(report_fd, EditorLaunchReport::kLaunchFailed, 126);
			}
			if (invoking_user) {
				ResetInvokingUserEnvironment(*invoking_user);
			}
			RunChildAsUser(*proof, command, report_fd);
		}

		// Signal dispositions while the editor runs. SIGINT and SIGQUIT, which the terminal sends
		// to the whole foreground group, are the editor's to act on, as under system(3): howdy
		// stays to say where the edit is. SIGCHLD gets its default: ignored, which a parent can
		// leave set across exec, it makes the kernel reap the editor, and waitpid has no status to
		// return.
		class EditorSignals {
		public:
			EditorSignals() noexcept
			    : interrupt_(SIGINT, SIG_IGN)
			    , quit_(SIGQUIT, SIG_IGN)
			    , child_(SIGCHLD, SIG_DFL) {}

			// In the editor's process, which keeps the default SIGCHLD.
			void RestoreForEditor() noexcept {
				interrupt_.Restore();
				quit_.Restore();
			}

		private:
			class ScopedDisposition {
			public:
				ScopedDisposition(int signal_number, void (*disposition)(int)) noexcept
				    : signal_number_(signal_number) {
					struct sigaction action{};
					action.sa_handler = disposition;
					changed_          = sigemptyset(&action.sa_mask) == 0 &&
					                    sigaction(signal_number_, &action, &previous_) == 0;
				}

				~ScopedDisposition() {
					Restore();
				}

				ScopedDisposition(const ScopedDisposition &)                     = delete;
				auto operator=(const ScopedDisposition &) -> ScopedDisposition & = delete;
				ScopedDisposition(ScopedDisposition &&)                          = delete;
				auto operator=(ScopedDisposition &&) -> ScopedDisposition &      = delete;

				void Restore() noexcept {
					if (std::exchange(changed_, false)) {
						(void)sigaction(signal_number_, &previous_, nullptr);
					}
				}

			private:
				int              signal_number_ = 0;
				struct sigaction previous_{};
				bool             changed_ = false;
			};

			ScopedDisposition interrupt_;
			ScopedDisposition quit_;
			ScopedDisposition child_;
		};

	}  // namespace

	auto RunForegroundEditor(const ForegroundEditorCommand     &command,
	                         const std::optional<InvokingUser> &invoking_user) -> ChildOutcome {
		using enum ChildStatus;
		if (!invoking_user && credentials::EffectiveUid() == 0) {
			return {.status = kInvalidRequest};
		}
		std::array<int, 2> report_pipe{};
		if (syscalls::PipeCloseOnExec(report_pipe) != 0) {
			return {.status = kSpawnFailed, .code = errno};
		}
		ScopedFd report_reader(report_pipe.front());
		ScopedFd report_writer(report_pipe.back());

		EditorSignals signals;
		const pid_t   child_pid = syscalls::Fork();
		if (child_pid < 0) {
			return {.status = kSpawnFailed, .code = errno};
		}

		if (child_pid == 0) {
			report_reader.Reset();
			signals.RestoreForEditor();
			try {
				StartEditor(command, invoking_user, report_writer.Get());
			} catch (...) {
				// Unwinding further would run the caller's cleanup a second time, in this process.
				ReportEditorLaunch(report_writer.Get(), EditorLaunchReport::kLaunchFailed, 126);
			}
		}

		report_writer.Reset();
		int wait_status = 0;
		if (howdy::native::RetryOnEintr([&] -> pid_t {
			    return syscalls::Waitpid(child_pid, wait_status);
		    }) < 0) {
			return {.status = kStatusLost, .code = errno};
		}

		unsigned char report_byte = 0;
		const ssize_t read_count  = howdy::native::RetryOnEintr([&] -> ssize_t {
			return read(report_reader.Get(), &report_byte, sizeof(report_byte));
		});
		// A report that cannot be read leaves it open whether an editor ran, and an editor can exit
		// with any code, so the result is lost and the copy is kept.
		if (read_count < 0) {
			return {.status = kStatusLost, .code = errno};
		}
		// The child reports only when it could not become an editor.
		if (read_count == 1) {
			return {
			    .status =
			        static_cast<EditorLaunchReport>(report_byte) == EditorLaunchReport::kUnavailable
				        ? kUnavailable
				        : kSpawnFailed,
			};
		}
		if (WIFEXITED(wait_status)) {
			return {.status = kExited, .code = WEXITSTATUS(wait_status)};
		}
		if (WIFSIGNALED(wait_status)) {
			return {.status = kSignalled, .code = WTERMSIG(wait_status)};
		}
		return {.status = kStatusLost};
	}

}  // namespace howdy::native
