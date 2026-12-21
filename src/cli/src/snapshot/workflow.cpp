#include "base/frame_limits.hpp"
#include "command_catalog/command_invocation.hpp"
#include "config/runtime_config_loader.hpp"
#include "snapshot/internal.hpp"
#include "support/atomic_files.hpp"
#include "support/fd_io.hpp"
#include "support/file_security.hpp"
#include "support/file_security/validation_root.hpp"
#include "vision/face_model.hpp"
#include "vision/frame_validation.hpp"
#include "vision/video_capture.hpp"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <iostream>
#include <limits>
#include <span>
#include <string>
#include <vector>

#include <opencv2/core.hpp>
#include <opencv2/core/base.hpp>
#include <opencv2/core/hal/interface.h>
#include <opencv2/core/mat.hpp>
#include <opencv2/core/types.hpp>
#include <opencv2/imgproc.hpp>

#include <sys/types.h>

namespace {

	constexpr int    kSnapshotExitOk        = 0;
	constexpr int    kSnapshotExitAbort     = 1;
	constexpr mode_t kSnapshotDirectoryMode = 0750;
	constexpr mode_t kSnapshotFileMode      = 0600;

	[[nodiscard]] auto ValidatedSnapshotWidth(const std::vector<cv::Mat>       &frames,
	                                          howdy::native::FrameChannelPolicy policy,
	                                          int max_width = std::numeric_limits<int>::max())
	    -> int {
		int combined_width = 0;
		for (const auto &frame : frames) {
			if (howdy::native::ValidateFrame(frame, policy) !=
			        howdy::native::FrameValidationStatus::kValid ||
			    frame.rows != frames.front().rows || frame.type() != frames.front().type() ||
			    frame.cols > max_width - combined_width) {
				return 0;
			}
			combined_width += frame.cols;
		}
		return combined_width;
	}

	[[nodiscard]] auto SnapshotImageExtension(const std::filesystem::path &path) -> std::string {
		const auto filename     = path.filename().string();
		const auto suffix_start = filename.rfind('.');
		return suffix_start == std::string::npos ? std::string{} : filename.substr(suffix_start);
	}

	[[nodiscard]] auto EnsureSnapshotDirectory(
	    const std::filesystem::path                                 &directory,
	    const howdy::native::file_security_internal::ValidationRoot &validation_root) -> bool {
		const auto log_root          = directory.parent_path();
		const auto log_root_security = howdy::native::CreateSecureDirectoryTree(
		    log_root, "Log directory", kSnapshotDirectoryMode, kSnapshotDirectoryMode,
		    howdy::native::DefaultSecureOwnerUid(), validation_root);
		if (!log_root_security.ok) {
			std::cerr << log_root_security.error_message << "\n";
			return false;
		}

		const auto directory_security = howdy::native::CreateSecureDirectoryTree(
		    directory, "Snapshot directory", kSnapshotDirectoryMode, kSnapshotDirectoryMode,
		    howdy::native::DefaultSecureOwnerUid(), validation_root);
		if (!directory_security.ok) {
			std::cerr << directory_security.error_message << "\n";
			return false;
		}
		return true;
	}

}  // namespace

auto howdy::native::snapshot_internal::PrepareSnapshotFrames(std::vector<cv::Mat> &frames) -> bool {
	const int width = ValidatedSnapshotWidth(frames, FrameChannelPolicy::kCameraInput);
	if (width == 0) {
		return false;
	}

	try {
		int remaining_width = kMaxFrameDimension;
		for (auto &frame : frames) {
			if (width > kMaxFrameDimension) {
				// Round height to nearest, but floor each width to fit the concatenated image.
				const int cols = std::max(1, frame.cols * kMaxFrameDimension / width);
				const int rows =
				    std::max(1, ((frame.rows * kMaxFrameDimension) + (width / 2)) / width);
				if (cols > remaining_width) {
					return false;
				}
				remaining_width -= cols;
				cv::resize(frame, frame, cv::Size(cols, rows), 0.0, 0.0, cv::INTER_AREA);
			}
			frame = FaceModel::PrepareFrame(frame);
		}
	} catch (...) {
		return false;
	}
	return true;
}

auto howdy::native::snapshot_internal::WriteSnapshotAtPath(
    const std::vector<cv::Mat> &frames, const std::vector<std::string> &text_lines,
    const std::filesystem::path &path, const SnapshotWriterDependencies &dependencies,
    AtomicFileCommitResult *commit_result) -> bool {
	if (commit_result != nullptr) {
		*commit_result = AtomicFileCommitResult::kNotCommitted;
	}
	if (dependencies.encode_image == nullptr || dependencies.sync_parent == nullptr) {
		return false;
	}
	if (ValidatedSnapshotWidth(frames, FrameChannelPolicy::kBgr, kMaxFrameDimension) == 0) {
		return false;
	}
	const auto extension = SnapshotImageExtension(path);
	if (extension.empty()) {
		return false;
	}

	if (!EnsureSnapshotDirectory(path.parent_path(), dependencies.validation_root)) {
		return false;
	}

	auto staged =
	    howdy::native::PrepareStagedFile(path, ".howdy-snapshot-", kSnapshotFileMode,
		                                 howdy::native::StagedFileMetadataPolicy::kUseDefaultMode,
		                                 howdy::native::StagedFileParentPolicy::kRequireExisting);
	if (!staged.has_value()) {
		return false;
	}

	try {
		const int frame_height = frames.front().rows;
		cv::Mat   snap;
		cv::hconcat(frames, snap);
		cv::Mat padded;
		cv::copyMakeBorder(snap, padded, 0, (static_cast<int>(text_lines.size()) * 20) + 40, 0, 0,
		                   cv::BORDER_CONSTANT, cv::Scalar(44, 44, 44));
		snap = padded;

		int padding_top = frame_height + 30;
		for (const auto &text_line : text_lines) {
			cv::putText(snap, text_line, cv::Point(30, padding_top), cv::FONT_HERSHEY_SIMPLEX, 0.4,
			            cv::Scalar(255, 255, 255), 0, cv::LINE_AA);
			padding_top += 20;
		}

		std::vector<uchar> encoded_bytes;
		if (!dependencies.encode_image(dependencies.context, extension, snap, &encoded_bytes) ||
		    encoded_bytes.empty() ||
		    !howdy::native::WriteAllToFd(staged->Fd().Get(),
		                                 std::as_bytes(std::span(encoded_bytes)))) {
			return false;
		}
	} catch (...) {
		return false;
	}
	const auto result = howdy::native::InstallStagedFile(
	    *staged, path, dependencies.sync_parent,
	    howdy::native::AtomicFileInstallPolicy::kNoReplaceExisting);
	if (commit_result != nullptr) {
		*commit_result = result;
	}
	return howdy::native::AtomicFileCommitIsDurable(result);
}

auto howdy::native::snapshot_internal::WriteSnapshotWithUniquePath(
    const std::vector<cv::Mat> &frames, const std::vector<std::string> &text_lines,
    const std::filesystem::path &base_path, const SnapshotWriterDependencies &dependencies,
    AtomicFileCommitResult *commit_result) -> std::filesystem::path {
	if (commit_result != nullptr) {
		*commit_result = AtomicFileCommitResult::kNotCommitted;
	}

	for (std::size_t collision_index = 0; collision_index < kMaxSnapshotNameAttempts;
	     ++collision_index) {
		auto candidate = collision_index == 0
		                     ? base_path
		                     : base_path.parent_path() / (base_path.stem().string() + "-" +
		                                                  std::to_string(collision_index) +
		                                                  base_path.extension().string());
		AtomicFileCommitResult candidate_result = AtomicFileCommitResult::kNotCommitted;
		if (WriteSnapshotAtPath(frames, text_lines, candidate, dependencies, &candidate_result)) {
			if (commit_result != nullptr) {
				*commit_result = candidate_result;
			}
			return candidate;
		}
		if (candidate_result != AtomicFileCommitResult::kDestinationExists) {
			if (commit_result != nullptr) {
				*commit_result = candidate_result;
			}
			return {};
		}
	}

	if (commit_result != nullptr) {
		*commit_result = AtomicFileCommitResult::kDestinationExists;
	}
	std::cerr << "Could not allocate unique snapshot filename after " << kMaxSnapshotNameAttempts
	          << " attempts\n";
	return {};
}

auto howdy::native::snapshot_internal::SnapshotMainWithDependencies(
    [[maybe_unused]] const howdy::native::CommandInvocation &invocation,
    const SnapshotDependencies                              &dependencies) -> int {
	if (dependencies.load_runtime_config == nullptr || dependencies.capture_frames == nullptr ||
	    dependencies.write_snapshot == nullptr) {
		return kSnapshotExitAbort;
	}

	auto config_result = dependencies.load_runtime_config(dependencies.context);
	if (config_result.status != howdy::native::RuntimeConfigLoadStatus::kOk ||
	    !config_result.config.has_value()) {
		std::cerr << config_result.error_message << "\n";
		return kSnapshotExitAbort;
	}
	const auto &config = *config_result.config;

	auto capture_result = dependencies.capture_frames(dependencies.context, config);
	switch (capture_result.status) {
		case SnapshotCaptureStatus::kOk:
			break;
		case SnapshotCaptureStatus::kOpenError:
			std::cerr << capture_result.error_message << "\n";
			return kSnapshotExitAbort;
		case SnapshotCaptureStatus::kReadError:
			std::cerr << howdy::native::kCameraReadFailureMessage << '\n';
			return kSnapshotExitAbort;
		default:
			std::cerr << "Internal error: unknown snapshot capture status\n";
			return kSnapshotExitAbort;
	}

	if (capture_result.frames.size() != kSnapshotFrameCount) {
		std::cerr << "Internal error: snapshot capture returned unexpected frame count\n";
		return kSnapshotExitAbort;
	}

	if (!PrepareSnapshotFrames(capture_result.frames)) {
		std::cerr << "Failed to write snapshot\n";
		return kSnapshotExitAbort;
	}

	const auto write_result =
	    dependencies.write_snapshot(dependencies.context, capture_result.frames, config);
	if (!write_result.ok || write_result.path.empty()) {
		std::cerr << "Failed to write snapshot\n";
		return kSnapshotExitAbort;
	}

	std::cout << "Snapshot saved to\n";
	std::cout << write_result.path.string() << "\n";
	return kSnapshotExitOk;
}
