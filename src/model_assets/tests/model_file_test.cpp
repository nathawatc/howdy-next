#include "base/absolute_path.hpp"
#include "model_assets/model_file.hpp"
#include "model_assets/opencv_model_manifest.hpp"
#include "model_assets/verified_model_asset.hpp"
#include "support/file_security.hpp"
#include "support/secure_open.hpp"
#include "support/trust_policy.hpp"
#include "test_support.hpp"

#include <algorithm>
#include <array>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

#include <unistd.h>

#include <opencv2/core/exception.hpp>
#include <opencv2/dnn/dnn.hpp>

#include <sys/stat.h>
#include <sys/types.h>

namespace {

	using howdy::test::Expect;
	using howdy::test::WriteFile;

	constexpr auto kNonPlaceholderFixture = "non-placeholder test bytes";

	auto Readiness(const std::filesystem::path &path, const std::string_view label = "Model file",
	               const std::optional<uid_t> owner_uid = std::nullopt)
	    -> howdy::native::OpenCvModelReadiness {
		const auto target = howdy::native::AbsolutePath::Parse(path.native());
		if (!target) {
			std::string_view reason = " must be absolute";
			if (path.native().contains('\0')) {
				reason = " must not contain NUL";
			} else if (path.is_absolute()) {
				reason = " must not contain '..' or '.'";
			}
			return {
			    .status        = howdy::native::OpenCvModelStatus::kInsecure,
			    .error_message = std::string(label) + std::string(reason),
			};
		}
		return howdy::native::CheckOpencvModelReadiness(
		    *target, label, owner_uid, {std::filesystem::current_path() / "howdy-model-file-test"});
	}

	auto TestVerifiedAssets(const std::filesystem::path &root) -> bool {
		namespace native = howdy::native;
		using enum native::OpenCvModelStatus;
		const auto path = native::AbsolutePath::Parse(root.native());
		if (!path) {
			return Expect(false, "model test fixture directory has a validated path");
		}
		const native::TrustPolicy policy{.owner = geteuid()};
		const auto                directory = native::OpenValidatedDirectory(*path, policy, {root});
		if (!directory) {
			return Expect(false, "model verification pins a trusted directory");
		}
		constexpr native::OpenCvModelDescriptor descriptor{
		    .filename = "verified-bytes.onnx",
		    .sha256   = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
		    .size     = 3,
		};
		const auto candidate = root / descriptor.filename;
		const auto verify =
		    [&] -> std::expected<native::VerifiedModelAsset, native::OpenCvModelReadiness> {
			return native::LoadVerifiedModelAsset(*directory, descriptor, policy);
		};
		const auto missing = verify();
		bool       ok      = Expect(!missing && missing.error().status == kMissing,
		                            "manifest verification distinguishes a missing model");
		ok &= Expect(WriteFile(candidate, "abc"), "write precisely the pinned bytes");
		const auto approved = verify();
		ok &= Expect(approved && std::ranges::equal(approved->Bytes(),
		                                            std::to_array<unsigned char>({'a', 'b', 'c'})),
		             "model proof holds the verified bytes");
		ok &= Expect(WriteFile(candidate, "def"), "change the file without changing its size");
		const auto wrong_digest = verify();
		ok &= Expect(!wrong_digest && wrong_digest.error().status == kInvalid,
		             "matching length with different contents cannot yield a proof");
		ok &= Expect(approved && std::ranges::equal(approved->Bytes(),
		                                            std::to_array<unsigned char>({'a', 'b', 'c'})),
		             "the proof survives changes to the file name");
		ok &= Expect(WriteFile(candidate, "abcd"), "write data beyond the manifest size");
		const auto too_long = verify();
		ok &= Expect(!too_long && too_long.error().status == kInvalid,
		             "an otherwise valid prefix cannot pass an oversized read");
		return ok;
	}

}  // namespace

auto main() -> int {
	namespace fs = std::filesystem;
	using howdy::native::OpenCvModelStatus;

	bool            ok        = true;
	const auto      temp_root = fs::current_path() / "howdy-model-file-test";
	std::error_code ec;
	fs::remove_all(temp_root, ec);
	fs::create_directories(temp_root, ec);
	ok &= Expect(!ec, "create temp root");
	ok &= TestVerifiedAssets(temp_root);

	const auto parentless           = fs::path("model.onnx");
	const auto parentless_readiness = Readiness(parentless);
	ok &= Expect(parentless_readiness.status == OpenCvModelStatus::kInsecure &&
	                 parentless_readiness.error_message.contains("must be absolute"),
	             "parentless model path is insecure");

	const auto valid = temp_root / "valid.onnx";
	ok &= Expect(WriteFile(valid, kNonPlaceholderFixture), "write non-placeholder bytes");
	const auto non_placeholder_readiness = Readiness(valid);
	ok &= Expect(non_placeholder_readiness.status == OpenCvModelStatus::kOk &&
	                 non_placeholder_readiness.error_message.empty(),
	             "readiness accepts secure non-placeholder bytes without parsing ONNX");
	const auto nul_readiness = Readiness(fs::path(valid.string() + std::string(1, '\0') + "x"));
	ok &= Expect(nul_readiness.status == OpenCvModelStatus::kInsecure &&
	                 nul_readiness.error_message == "Model file must not contain NUL",
	             "NUL in model file name is insecure although the parent is clean");
	fs::create_directory(temp_root / "dotdot-parent", ec);
	ok &= Expect(!ec, "create dotdot parent");
	// The '..' leaf resolves to a directory, which the regular-file check would also reject, so
	// assert the message to prove the '..' gate fired.
	const auto dotdot_readiness = Readiness(temp_root / "dotdot-parent" / "..");
	ok &= Expect(dotdot_readiness.status == OpenCvModelStatus::kInsecure &&
	                 dotdot_readiness.error_message.contains("must not contain '..'"),
	             "trailing '..' model path is insecure");
	bool onnx_rejected = false;
	try {
		onnx_rejected = cv::dnn::readNetFromONNX(valid.string()).empty();
	} catch (const cv::Exception &) {
		onnx_rejected = true;
	}
	ok &= Expect(onnx_rejected, "OpenCV rejects fabricated bytes as an ONNX model");

	const auto empty = temp_root / "empty.onnx";
	ok &= Expect(WriteFile(empty, ""), "write empty model");
	ok &= Expect(Readiness(empty).status == OpenCvModelStatus::kInvalid, "empty model is invalid");
	const auto empty_readiness = Readiness(empty);
	ok &= Expect(empty_readiness.error_message.contains("empty"),
	             "empty model diagnostic identifies empty file");

	const auto lfs_pointer = temp_root / "lfs-pointer.onnx";
	ok &= Expect(WriteFile(lfs_pointer, "version https://git-lfs.github.com/spec/v1\n"),
	             "write Git LFS pointer");
	ok &= Expect(Readiness(lfs_pointer).status == OpenCvModelStatus::kInvalid,
	             "Git LFS pointer is invalid");

	const auto mixed_lfs_pointer = temp_root / "mixed-lfs-pointer.onnx";
	ok &= Expect(WriteFile(mixed_lfs_pointer, " \tVeRsIoN HTTPS://GIT-LFS.GITHUB.COM/SPEC/V1\n"),
	             "write mixed-case Git LFS pointer");
	ok &= Expect(Readiness(mixed_lfs_pointer).status == OpenCvModelStatus::kInvalid,
	             "mixed-case Git LFS pointer with leading whitespace is invalid");

	const auto html = temp_root / "html.onnx";
	ok &= Expect(WriteFile(html, "<html>download error</html>"), "write HTML placeholder");
	const auto html_readiness = Readiness(html, "Custom model");
	ok &=
	    Expect(html_readiness.status == OpenCvModelStatus::kInvalid, "HTML placeholder is invalid");
	ok &= Expect(html_readiness.error_message.contains("Custom model") &&
	                 html_readiness.error_message.contains(html.string()),
	             "placeholder diagnostic includes label and path");

	const auto xml = temp_root / "xml.onnx";
	ok &= Expect(WriteFile(xml, "<?xml version=\"1.0\"?><error>download failed</error>"),
	             "write XML placeholder");
	ok &=
	    Expect(Readiness(xml).status == OpenCvModelStatus::kInvalid, "XML placeholder is invalid");

	const auto markup = temp_root / "markup.onnx";
	ok &= Expect(WriteFile(markup, " \t\r\n<response>download failed</response>"),
	             "write generic markup placeholder");
	ok &= Expect(Readiness(markup).status == OpenCvModelStatus::kInvalid,
	             "trimmed generic markup placeholder is invalid");

	const auto whitespace = temp_root / "whitespace.onnx";
	ok &= Expect(WriteFile(whitespace, " \t\r\n"), "write whitespace-only model content");
	ok &= Expect(Readiness(whitespace).status == OpenCvModelStatus::kOk,
	             "whitespace-only model content is not a placeholder");

	const auto missing = temp_root / "missing.onnx";
	ok &= Expect(Readiness(missing).status == OpenCvModelStatus::kMissing,
	             "missing model remains missing");

	const auto insecure = temp_root / "insecure.onnx";
	ok &= Expect(WriteFile(insecure, kNonPlaceholderFixture), "write insecure model");
	ok &= Expect(chmod(insecure.c_str(), 0664) == 0, "make model group-writable");
	ok &= Expect(Readiness(insecure).status == OpenCvModelStatus::kInsecure,
	             "group-writable model remains insecure");
	ok &= Expect(chmod(insecure.c_str(), 0602) == 0, "make model world-writable only");
	const auto world_writable_readiness = Readiness(insecure);
	ok &= Expect(world_writable_readiness.status == OpenCvModelStatus::kInsecure &&
	                 world_writable_readiness.error_message.contains("world-writable"),
	             "world-writable-only model remains insecure");
	ok &= Expect(chmod(insecure.c_str(), 0644) == 0, "restore insecure model mode");

	const auto unreadable = temp_root / "unreadable.onnx";
	ok &= Expect(WriteFile(unreadable, kNonPlaceholderFixture), "write unreadable model");
	ok &= Expect(chmod(unreadable.c_str(), 0000) == 0, "make model unreadable");
	if (geteuid() != 0) {
		const auto unreadable_readiness = Readiness(unreadable);
		ok &= Expect(unreadable_readiness.status == OpenCvModelStatus::kInsecure &&
		                 unreadable_readiness.error_message.contains("Failed to open"),
		             "unreadable model fails at open");
	}
	ok &= Expect(chmod(unreadable.c_str(), 0644) == 0, "restore unreadable model mode");

	const auto directory = temp_root / "directory.onnx";
	fs::create_directory(directory, ec);
	ok &= Expect(!ec && Readiness(directory).status == OpenCvModelStatus::kInsecure,
	             "directory used as model remains insecure");

	const auto insecure_parent = temp_root / "group-writable-parent";
	const auto insecure_child  = insecure_parent / "model.onnx";
	fs::create_directory(insecure_parent, ec);
	ok &= Expect(!ec && WriteFile(insecure_child, kNonPlaceholderFixture) &&
	                 chmod(insecure_parent.c_str(), 0775) == 0,
	             "create group-writable model parent");
	ok &= Expect(Readiness(insecure_child).status == OpenCvModelStatus::kInsecure,
	             "group-writable model parent remains insecure");

	const uid_t supplied_owner = getuid() == 0 ? static_cast<uid_t>(1) : static_cast<uid_t>(0);
	const auto  owner_mismatch = howdy::native::CheckSecurePath(
	    valid, howdy::native::SecurePathKind::kRegularFile, "Model file", supplied_owner);
	ok &= Expect(!owner_mismatch.ok &&
	                 owner_mismatch.error_message.contains("UID " + std::to_string(supplied_owner)),
	             "owner mismatch reports supplied UID");
	const auto owner_checked_readiness = Readiness(valid, "Model file", supplied_owner);
	ok &= Expect(
	    owner_checked_readiness.status == OpenCvModelStatus::kInsecure &&
	        owner_checked_readiness.error_message.contains("UID " + std::to_string(supplied_owner)),
	    "model readiness rejects explicit owner mismatch");

	const auto symlink = temp_root / "symlink.onnx";
	fs::create_symlink(valid, symlink, ec);
	ok &= Expect(!ec && Readiness(symlink).status == OpenCvModelStatus::kInsecure,
	             "symlink model remains insecure");

	const auto hard_link_source = temp_root / "hard-link-source.onnx";
	const auto hard_link        = temp_root / "hard-link.onnx";
	ok &= Expect(WriteFile(hard_link_source, kNonPlaceholderFixture), "create hard-link source");
	fs::create_hard_link(hard_link_source, hard_link, ec);
	ok &= Expect(!ec && Readiness(hard_link).status == OpenCvModelStatus::kInsecure,
	             "hard-linked model remains insecure");

	const auto fifo = temp_root / "fifo.onnx";
	ok &= Expect(mkfifo(fifo.c_str(), 0644) == 0, "create FIFO model path");
	const auto fifo_readiness = Readiness(fifo);
	ok &= Expect(fifo_readiness.status == OpenCvModelStatus::kInsecure &&
	                 fifo_readiness.error_message.contains("regular file"),
	             "FIFO model path is rejected as insecure without blocking");

	fs::remove_all(temp_root, ec);
	return ok ? 0 : 1;
}
