#include "storage/user_models.hpp"
#include "storage_readiness/user_model_limits.hpp"
#include "storage_readiness/user_model_status.hpp"
#include "storage_readiness/user_model_types.hpp"
#include "storage_readiness/verified_model_fd.hpp"
#include "storage_test/user_models_test_support.hpp"
#include "support/scoped_fd.hpp"
#include "support/secure_open.hpp"
#include "test_support.hpp"

#include <array>
#include <cstdio>
#include <filesystem>
#include <string>
#include <system_error>

#include <fcntl.h>
#include <unistd.h>

#include <sys/stat.h>
#include <sys/types.h>

namespace howdy::test::user_models {

	namespace {

		constexpr auto kBackend = "opencv_dnn_sface";
		constexpr auto kModel   = "sface.onnx";
		constexpr auto kTwoModels =
		    R"([{"id":1,"time":1,"label":"first","backend":"opencv_dnn_sface","model":"sface.onnx","data":[[0.1,0.2]]},)"
		    R"({"id":2,"time":2,"label":"second","backend":"opencv_dnn_sface","model":"sface.onnx","data":[[0.3,0.4],[0.5,0.6]]}])";

		auto WriteSecureModel(const std::filesystem::path &path, const std::string &content)
		    -> bool {
			return WriteFile(path, content) && chmod(path.c_str(), 0600) == 0;
		}

		auto OpenReadOnly(const std::filesystem::path &path) -> howdy::test::ScopedFd {
			return howdy::test::ScopedFd(open(path.c_str(), O_RDONLY | O_CLOEXEC));
		}

		auto LoadTransportModel(int descriptor, const std::filesystem::path &display_path,
		                        const std::string &backend, const std::string &model, uid_t owner)
		    -> howdy::native::UserModelLoadResult {
			namespace native = howdy::native;
			const auto proof = native::VerifyInheritedModelFd(
			    native::ScopedFd(fcntl(descriptor, F_DUPFD_CLOEXEC, 3)), owner);
			if (!proof) {
				return {
				    .status        = proof.error().kind == native::SecureOpenErrorKind::kEmptyFile
					                     ? native::UserModelStatus::kParseError
					                     : native::UserModelStatus::kInsecurePath,
				    .error_message = native::DescribeSecureOpenError(
				        proof.error(), "User model file", display_path, owner),
				};
			}
			return native::LoadUserModelsFromFd(*proof, display_path, backend, model);
		}

		auto ExpectStatus(const howdy::native::UserModelLoadResult &result,
		                  howdy::native::UserModelStatus status, const std::string &message)
		    -> bool {
			bool ok = Expect(result.status == status, message + " status");
			if (status != howdy::native::UserModelStatus::kOk &&
			    status != howdy::native::UserModelStatus::kNoModel) {
				ok &= Expect(!result.error_message.empty(), message + " has an error message");
			}
			ok &= Expect(status == howdy::native::UserModelStatus::kOk ||
			                 result.stored.encodings.empty(),
			             message + " has no encodings");
			return ok;
		}

	}  // namespace

	// Descriptors stand in for ones another process opened: no path is walked or opened, so only
	// the descriptor itself decides, and the shared file offset must not move.
	auto TestUserModelDescriptorLoading() -> bool {
		namespace fs = std::filesystem;
		using howdy::native::UserModelStatus;

		bool            ok        = true;
		const auto      temp_root = fs::current_path() / "howdy-user-models-fd-test";
		std::error_code ec;
		fs::remove_all(temp_root, ec);
		fs::create_directories(temp_root, ec);
		ok &= Expect(!ec, "create descriptor model temp root");

		const uid_t    owner        = geteuid();
		const fs::path display_path = "/etc/howdy/models/alice.dat";
		const auto     model_path   = temp_root / "alice.dat";
		ok &= Expect(WriteSecureModel(model_path, kTwoModels), "write descriptor model");

		{
			const auto model_fd = OpenReadOnly(model_path);
			ok &= Expect(model_fd.Valid() && lseek(model_fd.Get(), 7, SEEK_SET) == 7,
			             "open descriptor model away from offset 0");
			const auto result =
			    LoadTransportModel(model_fd.Get(), display_path, kBackend, kModel, owner);
			ok &= ExpectStatus(result, UserModelStatus::kOk, "descriptor model loads");
			ok &= Expect(result.stored.encodings.size() == 3 && result.stored.models.size() == 3 &&
			                 result.stored.models.at(0).id == 1 &&
			                 result.stored.models.at(2).label == "second",
			             "descriptor model flattens every encoding");
			ok &= Expect(lseek(model_fd.Get(), 0, SEEK_CUR) == 7,
			             "descriptor model load leaves the shared offset alone");

			const auto wrong_owner = LoadTransportModel(model_fd.Get(), display_path, kBackend,
			                                            kModel, static_cast<uid_t>(owner + 1));
			ok &= ExpectStatus(wrong_owner, UserModelStatus::kInsecurePath,
			                   "descriptor model with another owner");
			ok &= Expect(wrong_owner.error_message.contains(display_path.string()),
			             "descriptor model error names the display path");

			ok &= Expect(fchmod(model_fd.Get(), 0620) == 0, "make descriptor model group-writable");
			ok &= ExpectStatus(
			    LoadTransportModel(model_fd.Get(), display_path, kBackend, kModel, owner),
			    UserModelStatus::kInsecurePath, "group-writable descriptor model");
			ok &= Expect(fchmod(model_fd.Get(), 0602) == 0, "make descriptor model world-writable");
			ok &= ExpectStatus(
			    LoadTransportModel(model_fd.Get(), display_path, kBackend, kModel, owner),
			    UserModelStatus::kInsecurePath, "world-writable descriptor model");
			ok &= Expect(fchmod(model_fd.Get(), 0600) == 0, "restore descriptor model mode");
		}

		{
			// A second link is never accepted, whatever path the descriptor claims.
			const auto linked_path = temp_root / "alice-link.dat";
			ok &= Expect(link(model_path.c_str(), linked_path.c_str()) == 0,
			             "hard-link descriptor model");
			const auto model_fd = OpenReadOnly(model_path);
			ok &= ExpectStatus(LoadTransportModel(model_fd.Get(),
			                                      "/run/howdy/pam-1000-gen000/models/alice.dat",
			                                      kBackend, kModel, owner),
			                   UserModelStatus::kInsecurePath, "hard-linked descriptor model");
			ok &= Expect(unlink(linked_path.c_str()) == 0, "remove descriptor model hard link");
		}

		{
			const howdy::test::ScopedFd read_write(open(model_path.c_str(), O_RDWR | O_CLOEXEC));
			const auto                  result =
			    LoadTransportModel(read_write.Get(), display_path, kBackend, kModel, owner);
			ok &= ExpectStatus(result, UserModelStatus::kInsecurePath, "writable descriptor model");
			ok &= Expect(result.error_message.contains("must be open read-only"),
			             "writable descriptor model reports its open mode");

			const howdy::test::ScopedFd path_only(open(model_path.c_str(), O_PATH | O_CLOEXEC));
			ok &= ExpectStatus(
			    LoadTransportModel(path_only.Get(), display_path, kBackend, kModel, owner),
			    UserModelStatus::kInsecurePath, "O_PATH descriptor model");

			ok &= ExpectStatus(LoadTransportModel(-1, display_path, kBackend, kModel, owner),
			                   UserModelStatus::kInsecurePath, "negative descriptor model");

			const howdy::test::ScopedFd directory(
			    open(temp_root.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
			ok &= ExpectStatus(
			    LoadTransportModel(directory.Get(), display_path, kBackend, kModel, owner),
			    UserModelStatus::kInsecurePath, "directory descriptor model");

			const auto fifo_path = temp_root / "alice.fifo";
			ok &= Expect(mkfifo(fifo_path.c_str(), 0600) == 0, "create descriptor model FIFO");
			const howdy::test::ScopedFd fifo(
			    open(fifo_path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC));
			ok &=
			    ExpectStatus(LoadTransportModel(fifo.Get(), display_path, kBackend, kModel, owner),
				             UserModelStatus::kInsecurePath, "FIFO descriptor model");
		}

		const auto load_content =
		    [&](const std::string &label,
			    const std::string &content) -> howdy::native::UserModelLoadResult {
			const auto path = temp_root / (label + ".dat");
			ok &= Expect(WriteSecureModel(path, content), "write " + label + " descriptor model");
			const auto model_fd = OpenReadOnly(path);
			return LoadTransportModel(model_fd.Get(), display_path, kBackend, kModel, owner);
		};

		ok &= ExpectStatus(
		    load_content(
		        "oversized",
		        std::string(howdy::native::user_model_limits::kMaxUserModelFileBytes + 1, ' ')),
		    UserModelStatus::kParseError, "oversized descriptor model");
		ok &= ExpectStatus(load_content("malformed", "[{"), UserModelStatus::kParseError,
		                   "malformed descriptor model");
		ok &= ExpectStatus(load_content("empty-file", ""), UserModelStatus::kParseError,
		                   "empty descriptor model file");
		ok &= ExpectStatus(load_content("empty-list", "[]"), UserModelStatus::kNoModel,
		                   "empty descriptor model list");

		struct CompatibilityCase {
			const char     *label;
			const char     *json;
			const char     *expected_backend;
			const char     *expected_model;
			UserModelStatus expected_status;
		};

		const auto compatibility_cases = std::to_array<CompatibilityCase>({
		    {
		        .label = "matching-backend-and-model",
		        .json =
		            R"([{"id":1,"label":"ok","backend":"opencv_dnn_sface","model":"sface.onnx","data":[[0.1,0.2]]}])",
		        .expected_backend = kBackend,
		        .expected_model   = kModel,
		        .expected_status  = UserModelStatus::kOk,
		    },
		    {
		        .label = "legacy-omitted-model",
		        .json =
		            R"([{"id":1,"label":"legacy","backend":"opencv_dnn_sface","data":[[0.1,0.2]]}])",
		        .expected_backend = kBackend,
		        .expected_model   = kModel,
		        .expected_status  = UserModelStatus::kOk,
		    },
		    {
		        .label = "incompatible-backend",
		        .json =
		            R"([{"id":1,"label":"bad","backend":"other_backend","model":"sface.onnx","data":[[0.1,0.2]]}])",
		        .expected_backend = kBackend,
		        .expected_model   = kModel,
		        .expected_status  = UserModelStatus::kIncompatibleBackend,
		    },
		    {
		        .label = "incompatible-model",
		        .json =
		            R"([{"id":1,"label":"bad","backend":"opencv_dnn_sface","model":"other.onnx","data":[[0.1,0.2]]}])",
		        .expected_backend = kBackend,
		        .expected_model   = kModel,
		        .expected_status  = UserModelStatus::kIncompatibleModel,
		    },
		    {
		        .label = "both-mismatched-prefers-backend",
		        .json =
		            R"([{"id":1,"label":"bad","backend":"other_backend","model":"other.onnx","data":[[0.1,0.2]]}])",
		        .expected_backend = kBackend,
		        .expected_model   = kModel,
		        .expected_status  = UserModelStatus::kIncompatibleBackend,
		    },
		    {
		        .label = "empty-expected-model-accepts-any-model",
		        .json =
		            R"([{"id":1,"label":"any","backend":"opencv_dnn_sface","model":"other.onnx","data":[[0.1,0.2]]}])",
		        .expected_backend = kBackend,
		        .expected_model   = "",
		        .expected_status  = UserModelStatus::kOk,
		    },
		});
		for (const auto &test_case : compatibility_cases) {
			const auto path = temp_root / (std::string(test_case.label) + ".dat");
			ok &= Expect(WriteSecureModel(path, test_case.json),
			             std::string("write ") + test_case.label + " descriptor model");
			const auto model_fd = OpenReadOnly(path);
			ok &= ExpectStatus(LoadTransportModel(model_fd.Get(), display_path,
			                                      test_case.expected_backend,
			                                      test_case.expected_model, owner),
			                   test_case.expected_status,
			                   std::string("descriptor model compatibility: ") + test_case.label);
		}

		{
			// Once the file is unlinked (replaced or removed) it has no link left, and the load
			// fails closed instead of using the stale contents.
			const auto model_fd = OpenReadOnly(model_path);
			ok &= Expect(unlink(model_path.c_str()) == 0, "unlink descriptor model");
			ok &= ExpectStatus(
			    LoadTransportModel(model_fd.Get(), display_path, kBackend, kModel, owner),
			    UserModelStatus::kInsecurePath, "unlinked descriptor model");
		}

		fs::remove_all(temp_root, ec);
		return ok;
	}

}  // namespace howdy::test::user_models
