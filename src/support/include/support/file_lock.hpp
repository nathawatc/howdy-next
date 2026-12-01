#pragma once

#include "support/scoped_fd.hpp"

#include <filesystem>
#include <utility>

namespace howdy::native {

	class ScopedFileLock {
	public:
		ScopedFileLock() = default;

		explicit ScopedFileLock(ScopedFd fd)
		    : fd_(std::move(fd)) {}

		ScopedFileLock(const ScopedFileLock &)                     = delete;
		auto operator=(const ScopedFileLock &) -> ScopedFileLock & = delete;

		ScopedFileLock(ScopedFileLock &&other) noexcept
		    : fd_(std::move(other.fd_)) {}

		auto operator=(ScopedFileLock &&other) noexcept -> ScopedFileLock & {
			if (this != &other) {
				Release();
				fd_ = std::move(other.fd_);
			}
			return *this;
		}

		~ScopedFileLock() {
			Release();
		}

		[[nodiscard]] auto Get() const noexcept -> int {
			return fd_.Get();
		}

		void Release();

	private:
		ScopedFd fd_;
	};

	[[nodiscard]] auto LockFilePath(const std::filesystem::path &target_path)
	    -> std::filesystem::path;

}  // namespace howdy::native
