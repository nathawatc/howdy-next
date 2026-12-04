#pragma once

#include "face_model/internal.hpp"
#include "model_assets/model_file.hpp"
#include "runtime_paths/runtime_paths.hpp"
#include "vision/face_model.hpp"

#include <exception>
#include <filesystem>
#include <functional>
#include <string>
#include <utility>

namespace howdy::native {
	class FaceModelTestAccess {
	public:
		struct Backend {
			std::function<OpenCvModelReadiness(const std::filesystem::path &)> check_readiness;
			std::function<cv::Ptr<cv::FaceDetectorYN>(const std::string &, const cv::Size &, float,
			                                          float, int)>
			                                                                  create_detector;
			std::function<cv::Ptr<cv::FaceRecognizerSF>(const std::string &)> create_recognizer;
			std::function<void(const cv::Size &)>                             set_input_size;
			std::function<void(const cv::Mat &, cv::Mat &)>                   detect;
		};

		static auto Create(const FaceConfig &config, Backend backend) -> FaceModel {
			const auto models_dir = ResolveModelsDir();
			FaceModel  model(config, {
			                             .set_input_size = std::move(backend.set_input_size),
			                             .detect         = std::move(backend.detect),
			                         });
			if (!models_dir) {
				model.SetError(kFaceModelNotReadyMessage);
				return model;
			}
			const auto detector_path   = (models_dir->Path() / FaceModel::kYunetModel).string();
			const auto recognizer_path = (models_dir->Path() / FaceModel::kSfaceModel).string();
			try {
				if (!backend.check_readiness ||
				    backend.check_readiness(detector_path).status != OpenCvModelStatus::kOk ||
				    backend.check_readiness(recognizer_path).status != OpenCvModelStatus::kOk) {
					model.SetError(kFaceModelNotReadyMessage);
					return model;
				}
			} catch (const std::exception &) {
				model.SetError(kFaceModelNotReadyMessage);
				return model;
			}

			FaceModel::NetworkFactories factories;
			if (backend.create_detector) {
				factories.create_detector = [&] -> cv::Ptr<cv::FaceDetectorYN> {
					return backend.create_detector(detector_path, model.input_size_,
					                               config.yunet_score_threshold,
					                               config.yunet_nms_threshold, config.yunet_top_k);
				};
			}
			if (backend.create_recognizer) {
				factories.create_recognizer = [&] -> cv::Ptr<cv::FaceRecognizerSF> {
					return backend.create_recognizer(recognizer_path);
				};
			}
			model.InitializeNetworks(factories);
			return model;
		}
	};

}  // namespace howdy::native
