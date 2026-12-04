#include "support/scoped_fd.hpp"

#include "base/bit_flags.hpp"
#include "syscalls/internal.hpp"

#include <optional>

#include <fcntl.h>

namespace howdy::native {

	auto ScopedFd::Close() noexcept -> bool {
		return !Valid() || syscalls::Close(Release()) == 0;
	}

	auto TakeInheritedFd(int descriptor) noexcept -> std::optional<ScopedFd> {
		const int flags = syscalls::FcntlGetDescriptorFlags(descriptor);
		if (flags < 0) {
			return std::nullopt;
		}
		ScopedFd owned(descriptor);
		if (!HasAnyBits(flags, FD_CLOEXEC) && syscalls::FcntlSetDescriptorFlags({
		                                          .descriptor = descriptor,
		                                          .flags = CombineBitsAs<int>(flags, FD_CLOEXEC),
		                                      }) != 0) {
			return std::nullopt;
		}
		return owned;
	}

}  // namespace howdy::native
