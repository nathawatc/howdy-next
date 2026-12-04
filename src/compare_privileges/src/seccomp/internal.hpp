#pragma once

#include "compare_privileges/hardening_proofs.hpp"

#include <vector>

#include <linux/filter.h>
#include <linux/seccomp.h>
#include <linux/types.h>

namespace howdy::native::compare_privileges_internal {

#ifdef SECCOMP_SET_MODE_FILTER
	inline constexpr __u32 kSeccompSetModeFilter = SECCOMP_SET_MODE_FILTER;
#else
	inline constexpr __u32 kSeccompSetModeFilter = 1U;
#endif
#ifdef SECCOMP_FILTER_FLAG_TSYNC
	inline constexpr __u32 kSeccompFilterFlagTsync = SECCOMP_FILTER_FLAG_TSYNC;
#else
	inline constexpr __u32 kSeccompFilterFlagTsync = 1U;
#endif
#ifdef SECCOMP_RET_KILL_PROCESS
	inline constexpr __u32 kSeccompRetKillProcess = SECCOMP_RET_KILL_PROCESS;
#else
	inline constexpr __u32 kSeccompRetKillProcess = 0x80000000U;
#endif
#ifdef SECCOMP_RET_ERRNO
	inline constexpr __u32 kSeccompRetErrno = SECCOMP_RET_ERRNO;
#else
	inline constexpr __u32 kSeccompRetErrno = 0x00050000U;
#endif
#ifdef SECCOMP_RET_DATA
	inline constexpr __u32 kSeccompRetData = SECCOMP_RET_DATA;
#else
	inline constexpr __u32 kSeccompRetData = 0x0000ffffU;
#endif

	using SeccompFn = int (*)(void *context, unsigned int operation, unsigned int flags,
	                          void *args);

	struct CompareSeccompDependencies {
		void     *context = nullptr;
		SeccompFn seccomp = nullptr;
	};

	[[nodiscard]] auto BuildCompareSeccompFilter() -> std::vector<struct sock_filter>;

	[[nodiscard]] auto ApplyCompareSeccompFilter(const CompareSeccompDependencies &dependencies)
	    -> CompareSeccompResult;

}  // namespace howdy::native::compare_privileges_internal
