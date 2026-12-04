#pragma once

#include <filesystem>
#include <optional>

#include <sched.h>

namespace howdy::native {

	[[nodiscard]] auto ThreadCountFromAffinity(const cpu_set_t             &affinity,
	                                           const std::filesystem::path &sys_cpu_root) -> int;

}  // namespace howdy::native

namespace howdy::native::cpu_topology_detail {

	[[nodiscard]] auto CountPhysicalCores(const cpu_set_t             &affinity,
	                                      const std::filesystem::path &sys_cpu_root)
	    -> std::optional<int>;

}  // namespace howdy::native::cpu_topology_detail
