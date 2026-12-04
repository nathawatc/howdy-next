#pragma once

#include "base/path_component.hpp"
#include "support/scoped_fd.hpp"
#include "support/secure_open.hpp"

#include <cstdint>
#include <expected>

#include <sys/types.h>

namespace howdy::native {

	enum class CommitOutcome : std::uint8_t {
		kDurable,
		kMayHaveCommitted,
		kFailed,
	};

	class ValidatedStagedFile;

	[[nodiscard]] auto StageFile(const ValidatedDirFd &directory, PathComponent destination)
	    -> std::expected<ValidatedStagedFile, SecureOpenError>;

	// Owns the staging inode and its directory. The destination remains relative to that
	// directory even if its pathname changes.
	class ValidatedStagedFile final {
	public:
		ValidatedStagedFile(ValidatedStagedFile &&other) noexcept;
		auto operator=(ValidatedStagedFile &&) -> ValidatedStagedFile &      = delete;
		ValidatedStagedFile(const ValidatedStagedFile &)                     = delete;
		auto operator=(const ValidatedStagedFile &) -> ValidatedStagedFile & = delete;
		~ValidatedStagedFile();

		[[nodiscard]] auto Descriptor() const noexcept -> const ScopedFd & {
			return staged_;
		}

		[[nodiscard]] auto Commit() && -> CommitOutcome;

	private:
		friend auto StageFile(const ValidatedDirFd &directory, PathComponent destination)
		    -> std::expected<ValidatedStagedFile, SecureOpenError>;

		struct Names {
			PathComponent staged;
			PathComponent destination;
		};

		struct Inode {
			dev_t device;
			ino_t number;
		};

		ValidatedStagedFile(ScopedFd directory, ScopedFd staged, Names names, Inode inode) noexcept;
		[[nodiscard]] auto StillNamed() const noexcept -> bool;
		void               Cleanup() noexcept;

		ScopedFd directory_;
		ScopedFd staged_;
		Names    names_;
		Inode    inode_;
		bool     pending_ = true;
	};

}  // namespace howdy::native
