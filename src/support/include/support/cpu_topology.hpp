#pragma once

#include <filesystem>

#include <sched.h>

namespace howdy::native {

	// Threads OpenCV should use: the physical core count, or every allowed CPU when the topology
	// cannot be read (the same count OpenCV picks by default, so that case is unchanged). Never 0,
	// so compare always sets an explicit count; an OpenMP-backend OpenCV otherwise falls back to
	// OMP_NUM_THREADS, which compare pins to 1.
	[[nodiscard]] auto ThreadCountFromAffinity(const cpu_set_t             &affinity,
	                                           const std::filesystem::path &sys_cpu_root) -> int;
	[[nodiscard]] auto AvailableThreadCount() -> int;

}  // namespace howdy::native
