#include "cli/config.hpp"

#include "cli/config/edit_session.hpp"
#include "cli/config/internal.hpp"
#include "command_catalog/command_invocation.hpp"
#include "config/config_utils.hpp"

#include <cstddef>
#include <iostream>
#include <string>

namespace {

	constexpr int kConfigExitOk    = 0;
	constexpr int kConfigExitAbort = 1;

	void PrintEditorReady(void *context) {
		(void)context;
		std::cout << "Editing config.ini\n";
	}

	void PrintEditKept(const howdy::native::config_internal::ConfigEditResult &result) {
		std::cout << "Edited config was kept: " << result.temp_path.string() << "\n";
	}

	void PrintConfigInstallError(const howdy::native::config_internal::ConfigEditResult &result) {
		if (result.status ==
		    howdy::native::config_internal::ConfigEditStatus::kInvalidEditedConfig) {
			if (!result.error.empty()) {
				std::cout << result.error << "\n";
			}
			std::cout << "Edited config is invalid and was not installed: "
			          << result.temp_path.string() << "\n";
			return;
		}
		std::cout << (result.error.empty() ? howdy::native::kEditedConfigInstallFailedMessage
		                                   : result.error)
		          << "\n";
		if (!result.temp_path.empty()) {
			PrintEditKept(result);
		}
	}

}  // namespace

auto howdy::native::config_internal::ConfigMainWithDependencies(
    const howdy::native::CommandInvocation &invocation, const ConfigEditDependencies &dependencies)
    -> int {
	(void)invocation;

	const ConfigEditSession session(dependencies);
	const auto result = session.Run(ConfigEditRequest{.editor_ready = PrintEditorReady});

	switch (result.status) {
		case ConfigEditStatus::kDependenciesUnavailable:
			return kConfigExitAbort;
		case ConfigEditStatus::kInvokingIdentityInvalid:
			std::cout << "Invalid privilege-wrapper identity; config edit aborted\n";
			return kConfigExitAbort;
		case ConfigEditStatus::kInvokingIdentityConflicting:
			std::cout << "Conflicting privilege-wrapper identity; config edit aborted\n";
			return kConfigExitAbort;
		case ConfigEditStatus::kOk:
			std::cout << "Config updated\n";
			return kConfigExitOk;
		case ConfigEditStatus::kNoChanges:
			std::cout << "No config changes made\n";
			if (!result.error.empty()) {
				// The config is invalid as it is.
				std::cout << result.error << "\n";
				return kConfigExitAbort;
			}
			return kConfigExitOk;
		case ConfigEditStatus::kEditorUnavailable:
			std::cout << "Error: No suitable text editor found.\n";
			std::cout << "Set EDITOR to an executable name or path, or install one of: ";
			for (std::size_t index = 0; index < kFallbackEditors.size(); ++index) {
				if (index > 0) {
					std::cout << ", ";
				}
				std::cout << kFallbackEditors.at(index);
			}
			std::cout << ".\n";
			return kConfigExitAbort;
		case ConfigEditStatus::kSecurityCheckFailed:
		case ConfigEditStatus::kConfigUnreadable:
			std::cout << result.error << "\n";
			return kConfigExitAbort;
		case ConfigEditStatus::kTempCreateFailed:
			std::cout << "Failed to prepare a temporary config copy\n";
			return kConfigExitAbort;
		case ConfigEditStatus::kEditorLaunchFailed:
			std::cout << "Failed to launch editor\n";
			return kConfigExitAbort;
		case ConfigEditStatus::kEditorFailed:
			std::cout << "Editor exited unsuccessfully; config not updated\n";
			return kConfigExitAbort;
		case ConfigEditStatus::kEditorFailedEditKept:
			// Also when the editor's result was lost, so the copy may hold no edit.
			std::cout << "Editor did not report success; config not updated\n"
			          << "Copy that may hold edits was kept: " << result.temp_path.string() << "\n";
			return kConfigExitAbort;
		case ConfigEditStatus::kReadFailed:
			std::cout << howdy::native::kEditedConfigInstallFailedMessage << '\n';
			return kConfigExitAbort;
		case ConfigEditStatus::kEditedConfigUnreadable:
		case ConfigEditStatus::kInvalidEditedConfig:
		case ConfigEditStatus::kConfigChanged:
		case ConfigEditStatus::kInstallFailed:
			PrintConfigInstallError(result);
			return kConfigExitAbort;
	}

	return kConfigExitAbort;
}

auto ConfigMain(const howdy::native::CommandInvocation &invocation) -> int {
	return howdy::native::config_internal::ConfigMainWithDependencies(
	    invocation, howdy::native::config_internal::DefaultConfigEditDependencies());
}
