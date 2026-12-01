#pragma once

namespace howdy::native::auth_helper::command {

	__attribute__((visibility("hidden"))) auto Run(int argc, char **argv) noexcept -> int;

}  // namespace howdy::native::auth_helper::command
