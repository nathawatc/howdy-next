#include "support/file_lock.hpp"

#include "support/eintr.hpp"
#include "syscalls/internal.hpp"

#include <filesystem>

#include <sys/file.h>

namespace howdy::native {

	void ScopedFileLock::Release() {
		if (!fd_.Valid()) {
			return;
		}
		(void)RetryOnEintr([this] -> int {
			return syscalls::Flock(fd_.Get(), LOCK_UN);
		});
		fd_.Reset();
	}

	auto LockFilePath(const std::filesystem::path &target_path) -> std::filesystem::path {
		return target_path.string() + ".lock";
	}

}  // namespace howdy::native
