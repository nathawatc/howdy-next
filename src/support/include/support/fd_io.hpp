#pragma once

#include "support/scoped_fd.hpp"

#include <cstddef>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include <sys/types.h>

namespace howdy::native {

	struct BoundedReadResult {
		std::string output;
		bool        hit_limit    = false;
		bool        read_error   = false;
		int         error_number = 0;
	};

	struct BoundedReadRequest {
		int         fd            = -1;
		std::size_t max_bytes     = 0;
		std::size_t reserve_bytes = 0;
		// Set to read with pread from this offset: the descriptor's file offset, which an
		// inherited descriptor shares with other processes, never moves.
		std::optional<off_t> offset;
	};

	[[nodiscard]] auto WriteAllToFd(int fd, std::span<const std::byte> data) -> bool;
	[[nodiscard]] auto WriteAllToFd(int fd, const char *data, std::size_t size) -> bool;
	[[nodiscard]] auto WriteAllToFd(int fd, std::string_view content) -> bool;
	// fsync, retried on EINTR.
	[[nodiscard]] auto SyncFd(int fd) -> bool;
	[[nodiscard]] auto ReadAt(const ScopedFd &file, std::span<std::byte> buffer, off_t offset)
	    -> std::expected<std::size_t, int>;
	[[nodiscard]] auto ReadFdToStringBounded(BoundedReadRequest request) -> BoundedReadResult;

}  // namespace howdy::native
