#include "app/howdy.hpp"
#include "cli/command_table.hpp"

// app dispatches and cli implements the commands; only this composition sees both.
auto main(int argc, char **argv) -> int {
	return howdy::native::RunHowdyEntrypoint(argc, argv, [](int count, char **values) -> int {
		return howdy::native::HowdyMainWithDependencies(
		    count, values,
		    howdy::native::ProductionHowdyDependencies(howdy::native::ProductionCommandMains()));
	});
}
