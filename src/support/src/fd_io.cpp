#include "support/fd_io.hpp"

#include "support/eintr.hpp"
#include "support/scoped_fd.hpp"
#include "syscalls/internal.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <expected>
#include <span>
#include <string_view>

#include <sys/types.h>

namespace howdy::native {

	auto WriteAllToFd(int fd, std::span<const std::byte> data) -> bool {
		auto remaining = data;
		while (!remaining.empty()) {
			const auto bytes_written = RetryOnEintr([&] -> ssize_t {
				return syscalls::Write(fd, remaining.data(), remaining.size());
			});
			if (bytes_written <= 0) {
				return false;
			}
			remaining = remaining.subspan(static_cast<std::size_t>(bytes_written));
		}
		return true;
	}

	auto WriteAllToFd(int fd, const char *data, std::size_t size) -> bool {
		if (size == 0) {
			return true;
		}
		if (data == nullptr) {
			return false;
		}
		return WriteAllToFd(fd, std::as_bytes(std::span<const char>(data, size)));
	}

	auto WriteAllToFd(int fd, std::string_view content) -> bool {
		return WriteAllToFd(fd, content.data(), content.size());
	}

	auto SyncFd(int fd) -> bool {
		return fd >= 0 && RetryOnEintr([fd] -> int {
			                  return syscalls::Fsync(fd);
		                  }) == 0;
	}

	auto ReadAt(const ScopedFd &file, std::span<std::byte> buffer, off_t offset)
	    -> std::expected<std::size_t, int> {
		const auto count = RetryOnEintr([&] -> ssize_t {
			return syscalls::Pread(file.Get(), buffer.data(), buffer.size(), offset);
		});
		if (count < 0) {
			return std::unexpected(errno);
		}
		return static_cast<std::size_t>(count);
	}

	auto ReadFdToStringBounded(BoundedReadRequest request) -> BoundedReadResult {
		BoundedReadResult result;
		if (request.max_bytes == 0) {
			return result;
		}

		// Capacity is only an allocation hint: always read until EOF or the bound.
		if (request.reserve_bytes > 0) {
			result.output.reserve(std::min(request.reserve_bytes, request.max_bytes));
		}

		std::array<char, 16384> buffer{};
		while (result.output.size() < request.max_bytes) {
			const std::size_t remaining     = request.max_bytes - result.output.size();
			const std::size_t bytes_to_read = std::min(remaining, buffer.size());
			const ssize_t     bytes_read    = RetryOnEintr([&] -> ssize_t {
				if (request.offset.has_value()) {
					return syscalls::Pread(request.fd, buffer.data(), bytes_to_read,
					                       *request.offset +
					                           static_cast<off_t>(result.output.size()));
				}
				return syscalls::Read(request.fd, buffer.data(), bytes_to_read);
			});
			if (bytes_read < 0) {
				result.read_error   = true;
				result.error_number = errno;
				break;
			}
			if (bytes_read == 0) {
				break;
			}

			result.output.append(buffer.data(), static_cast<std::size_t>(bytes_read));
		}

		result.hit_limit = result.output.size() == request.max_bytes;
		return result;
	}

}  // namespace howdy::native
