#pragma once

#include "app/howdy.hpp"
#include "command_catalog/command_catalog.hpp"
#include "support/invoking_user.hpp"

#include <array>
#include <optional>
#include <string>
#include <vector>

#include <sys/types.h>

namespace howdy::test::dispatch {

	using CommandMain = howdy::native::CommandMain;
	using CommandMains =
	    std::array<CommandMain, static_cast<std::size_t>(howdy::native::CommandId::kCount)>;

	struct Context {
		std::string                           resolved_user = "alice";
		howdy::native::InvokingIdentityStatus identity_status =
		    howdy::native::InvokingIdentityStatus::kResolved;
		uid_t                                           effective_uid = 0;
		std::optional<howdy::native::CommandInvocation> command_invocation;
		int                                             command_result = 0;
		std::optional<howdy::native::CommandId>         command_id;
		int                                             resolve_user_calls  = 0;
		int                                             effective_uid_calls = 0;
	};

	struct RunResult {
		int         status;
		std::string output;
		std::string error;
	};

	auto Run(Context &context, std::vector<std::string> arguments) -> RunResult;
	auto Run(Context &context, std::vector<std::string> arguments, CommandMain list_callback)
	    -> RunResult;
	auto Run(Context &context, std::vector<std::string> arguments, CommandMain list_callback,
	         CommandMains command_mains) -> RunResult;
	auto RunRaw(Context &context, int argc, char **argv) -> RunResult;
	auto RunHowdyCompletionTests() -> bool;

}  // namespace howdy::test::dispatch
