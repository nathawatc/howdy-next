#include "support/scoped_fd.hpp"

#include "syscalls/internal.hpp"

namespace howdy::native {

	auto ScopedFd::Close() noexcept -> bool {
		return !Valid() || syscalls::Close(Release()) == 0;
	}

}  // namespace howdy::native
