#pragma once

#include "test_support.hpp"

namespace howdy::test::config_cli {

	using howdy::test::ScopedEnvironmentVariable;
	using howdy::test::StreamRedirect;

	auto RunConfigCliCallbackExceptionTest() -> bool;
	auto RunConfigCliIntegrationTests() -> bool;
	auto RunConfigCliWorkflowTests() -> bool;
	auto RunEditorSignalTest() -> bool;
	auto RunUnreadableEditTest() -> bool;
	auto RunEditorOwnerChangeTest() -> bool;

}  // namespace howdy::test::config_cli
