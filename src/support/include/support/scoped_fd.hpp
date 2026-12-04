#pragma once

#include <optional>

namespace howdy::native {

	class ScopedFd {
	public:
		ScopedFd() noexcept = default;

		explicit ScopedFd(int fd) noexcept
		    : fd_(fd) {}

		ScopedFd(const ScopedFd &)                     = delete;
		auto operator=(const ScopedFd &) -> ScopedFd & = delete;

		ScopedFd(ScopedFd &&other) noexcept
		    : fd_(other.Release()) {}

		auto operator=(ScopedFd &&other) noexcept -> ScopedFd & {
			if (this != &other) {
				Reset(other.Release());
			}
			return *this;
		}

		~ScopedFd() {
			Reset();
		}

		[[nodiscard]] auto Get() const noexcept -> int {
			return fd_;
		}

		[[nodiscard]] auto Valid() const noexcept -> bool {
			return fd_ >= 0;
		}

		[[nodiscard]] auto Close() noexcept -> bool;

		auto Reset(int fd = -1) noexcept -> void {
			(void)Close();
			fd_ = fd;
		}

		[[nodiscard]] auto Release() noexcept -> int {
			const int fd = fd_;
			fd_          = -1;
			return fd;
		}

	private:
		int fd_ = -1;
	};

	// The transport transfers ownership of an announced, open descriptor. Set FD_CLOEXEC after
	// exec before the caller can open other files or spawn another child.
	[[nodiscard]] auto TakeInheritedFd(int descriptor) noexcept -> std::optional<ScopedFd>;

}  // namespace howdy::native
