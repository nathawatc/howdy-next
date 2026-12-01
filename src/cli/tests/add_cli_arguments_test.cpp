#include "base/face_metric.hpp"
#include "cli_test/add_cli_test_support.hpp"
#include "storage_readiness/user_model_status.hpp"
#include "vision/face_model.hpp"

#include <iosfwd>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace howdy::test::add_cli {

	namespace {

		auto SuccessfulEnrollmentAppendsExpectedModel() -> bool {
			auto      context = MakeSuccessContext();
			const int result =
			    RunAdd(context, {.resolved_user = "alice", .positionals = {"front-door"}});

			bool ok = true;
			ok &= Expect(result == 0, "successful add returns 0");
			ok &= Expect(context.load_calls == 1, "runtime config loaded once");
			ok &= Expect(context.preflight_calls == 1, "preflight callback called once");
			ok &= Expect(context.preflight_user == "alice", "preflight callback receives user");
			ok &= Expect(context.preflight_config.video.dark_threshold == 32.0F,
			             "preflight callback receives runtime config");
			ok &= Expect(context.capture_calls == 1, "capture callback called once");
			ok &= Expect(!context.capture_plain, "non-plain flag reaches capture callback");
			ok &= Expect(context.capture_user == "alice", "capture callback receives user");
			ok &= Expect(context.capture_config.video.dark_threshold == 32.0F,
			             "capture callback receives runtime config");
			ok &= Expect(context.capture_label == "front-door", "capture callback receives label");
			ok &= Expect(context.append_calls == 1, "append callback called once");
			ok &= Expect(context.appended_user == "alice", "append callback receives user");
			ok &= Expect(context.appended_entry.label == "front-door",
			             "append callback receives label");
			ok &= Expect(context.appended_entry.backend == howdy::native::FaceModel::kBackendName,
			             "append callback receives backend");
			ok &= Expect(context.appended_entry.metric == howdy::native::FaceMetric::kCosine,
			             "append callback receives metric");
			ok &= Expect(context.appended_entry.model == howdy::native::FaceModel::kSfaceModel,
			             "append callback receives model");
			ok &= Expect(context.appended_entry.encodings.size() == 1,
			             "append callback receives one encoding vector");
			ok &= Expect(context.appended_entry.encodings.front().size() == 1,
			             "append callback receives one encoding value");
			ok &= Expect(context.appended_entry.encodings.front().front() == 0.125F,
			             "append callback receives encoding");
			ok &= Expect((context.events ==
			              std::vector<std::string>{"load", "preflight", "capture", "append"}),
			             "successful add orders callbacks");
			return ok;
		}

		auto SuccessfulInteractiveFlowPromptsAfterPreflight() -> bool {
			auto                     context = MakeSuccessContext();
			std::istringstream       input("front-door\n");
			std::ostringstream const output;
			context.input_stream = &input;
			StreamRedirect const redirect(std::cin, input.rdbuf(), std::cout, output.rdbuf());

			const int result = RunAdd(context, {.resolved_user = "alice"});

			bool ok = true;
			ok &= Expect(result == 0, "interactive successful add returns 0");
			ok &= Expect(context.preflight_calls == 1, "interactive add calls preflight");
			ok &= Expect(context.preflight_saw_unread_input,
			             "preflight runs before label input is consumed");
			ok &= Expect(context.capture_calls == 1, "interactive add calls capture");
			ok &= Expect(context.capture_label == "front-door", "capture receives entered label");
			ok &= Expect(context.append_calls == 1, "interactive add calls append");
			ok &= Expect(context.appended_entry.label == "front-door",
			             "append receives entered label");
			ok &= Expect(output.str().contains("Enter a label for this new model [automatic]: "),
			             "interactive add prompts for label");
			ok &= Expect((context.events ==
			              std::vector<std::string>{"load", "preflight", "capture", "append"}),
			             "interactive add orders callbacks");
			return ok;
		}

		auto ExplicitEmptyLabelStillPrompts() -> bool {
			auto                     context = MakeSuccessContext();
			std::istringstream       input("front-door\n");
			std::ostringstream const output;
			context.input_stream = &input;
			StreamRedirect const redirect(std::cin, input.rdbuf(), std::cout, output.rdbuf());

			const int result = RunAdd(context, {.resolved_user = "alice", .positionals = {""}});

			bool ok = true;
			ok &= Expect(result == 0, "explicit empty label add returns 0");
			ok &= Expect(output.str().contains("Enter a label for this new model [automatic]: "),
			             "explicit empty label still prompts for a label");
			ok &= Expect(context.capture_label == "front-door",
			             "explicit empty label uses entered label for capture");
			ok &= Expect(context.appended_entry.label == "front-door",
			             "explicit empty label uses entered label for append");
			return ok;
		}

		auto PlainModeSkipsLabelPrompt() -> bool {
			auto                     context = MakeSuccessContext();
			std::istringstream       input("front-door\n");
			std::ostringstream const output;
			context.input_stream = &input;
			StreamRedirect const redirect(std::cin, input.rdbuf(), std::cout, output.rdbuf());

			const int result = RunAdd(context, {.resolved_user = "alice", .plain = true});

			bool ok = true;
			ok &= Expect(result == 0, "plain add returns 0");
			ok &= Expect(context.capture_plain, "plain flag reaches capture callback");
			ok &= Expect(context.capture_label.empty(), "plain mode leaves automatic label empty");
			ok &=
			    Expect(context.appended_entry.label.empty(), "plain mode appends automatic label");
			ok &=
			    Expect(input.tellg() == std::streampos(0), "plain mode leaves label input unread");
			ok &= Expect(!output.str().contains("Enter a label for this new model"),
			             "plain mode skips label prompt");
			return ok;
		}

		auto YesFlagSkipsLabelPrompt() -> bool {
			auto                     context = MakeSuccessContext();
			std::istringstream       input("front-door\n");
			std::ostringstream const output;
			context.input_stream = &input;
			StreamRedirect const redirect(std::cin, input.rdbuf(), std::cout, output.rdbuf());

			const int result = RunAdd(context, {.resolved_user = "alice", .assume_yes = true});

			bool ok = true;
			ok &= Expect(result == 0, "yes add returns 0");
			ok &= Expect(!context.capture_plain, "yes flag does not imply plain mode");
			ok &= Expect(context.capture_label.empty(), "yes mode leaves automatic label empty");
			ok &= Expect(context.appended_entry.label.empty(), "yes mode appends automatic label");
			ok &= Expect(input.tellg() == std::streampos(0), "yes mode leaves label input unread");
			ok &= Expect(!output.str().contains("Enter a label for this new model"),
			             "yes mode skips label prompt");
			return ok;
		}

		auto CommandLabelPreservesCsvCharacters() -> bool {
			auto context = MakeSuccessContext();

			const int result =
			    RunAdd(context, {.resolved_user = "alice", .positionals = {"front,\"door"}});

			bool ok = true;
			ok &= Expect(result == 0, "CSV-character label add returns 0");
			ok &= Expect(context.capture_label == "front,\"door",
			             "capture preserves comma and quote in label");
			ok &= Expect(context.appended_entry.label == "front,\"door",
			             "append preserves comma and quote in label");
			return ok;
		}

		auto InvalidLabelStopsBeforeCapture() -> bool {
			auto context = MakeSuccessContext();

			const int result =
			    RunAdd(context, {.resolved_user = "alice", .positionals = {"bad/name"}});

			bool ok = true;
			ok &= Expect(result == 1, "invalid label returns 1");
			ok &= Expect(context.load_calls == 0, "invalid label skips config load");
			ok &= Expect(context.preflight_calls == 0, "invalid label skips preflight");
			ok &= Expect(context.capture_calls == 0, "invalid label skips camera capture");
			ok &= Expect(context.append_calls == 0, "invalid label skips storage mutation");
			return ok;
		}

		auto LongCommandLabelStopsBeforeCapture() -> bool {
			auto context = MakeSuccessContext();

			const int at_limit = RunAdd(
			    context, {.resolved_user = "alice", .positionals = {"abcdefghijklmnopqrstuvwx"}});
			bool ok = true;
			ok &= Expect(at_limit == 0, "24-byte command label is accepted");
			ok &= Expect(context.appended_entry.label == "abcdefghijklmnopqrstuvwx",
			             "24-byte command label is stored unchanged");

			auto      long_context = MakeSuccessContext();
			const int too_long =
			    RunAdd(long_context,
				       {.resolved_user = "alice", .positionals = {"abcdefghijklmnopqrstuvwxy"}});
			ok &= Expect(too_long == 1, "25-byte command label returns 1");
			ok &= Expect(long_context.load_calls == 0, "long label skips config load");
			ok &= Expect(long_context.capture_calls == 0, "long label skips camera capture");
			ok &= Expect(long_context.append_calls == 0, "long label skips storage mutation");
			return ok;
		}

		auto InteractiveLabelTruncatesTo24Characters() -> bool {
			auto                     context = MakeSuccessContext();
			std::istringstream const input("abcdefghijklmnopqrstuvwxyz\n");
			std::ostringstream const output;
			StreamRedirect const     redirect(std::cin, input.rdbuf(), std::cout, output.rdbuf());

			const int result = RunAdd(context, {.resolved_user = "alice"});

			bool ok = true;
			ok &= Expect(result == 0, "long interactive label add returns 0");
			ok &= Expect(context.capture_label == "abcdefghijklmnopqrstuvwx",
			             "capture receives truncated interactive label");
			ok &= Expect(context.appended_entry.label == "abcdefghijklmnopqrstuvwx",
			             "append receives truncated interactive label");
			return ok;
		}

		auto InteractiveInvalidLabelStopsBeforeCapture() -> bool {
			auto                     context = MakeSuccessContext();
			std::istringstream const input("bad/name\n");
			std::ostringstream const output;
			StreamRedirect const     redirect(std::cin, input.rdbuf(), std::cout, output.rdbuf());

			const int result = RunAdd(context, {.resolved_user = "alice"});

			bool ok = true;
			ok &= Expect(result == 1, "invalid interactive label returns 1");
			ok &= Expect(context.capture_calls == 0, "invalid interactive label skips capture");
			ok &= Expect(context.append_calls == 0, "invalid interactive label skips append");
			return ok;
		}

		auto InteractiveLabelTruncatesOnUtf8Boundary() -> bool {
			auto context = MakeSuccessContext();
			// 23 ASCII bytes, then a 3-byte Thai character that straddles the 24-byte limit.
			std::istringstream const input("abcdefghijklmnopqrstuvw\xE0\xB8\x81z\n");
			std::ostringstream const output;
			StreamRedirect const     redirect(std::cin, input.rdbuf(), std::cout, output.rdbuf());

			const int result = RunAdd(context, {.resolved_user = "alice"});

			bool ok = true;
			ok &= Expect(result == 0, "multibyte interactive label add returns 0");
			ok &= Expect(context.appended_entry.label == "abcdefghijklmnopqrstuvw",
			             "interactive label is cut before a split UTF-8 character");
			return ok;
		}

		auto AppendFailureReturnsError() -> bool {
			auto context          = MakeSuccessContext();
			context.append_result = howdy::native::UserModelMutationResult{
			    .status        = howdy::native::UserModelStatus::kWriteFailed,
			    .error_message = "append failed",
			};

			const int result =
			    RunAdd(context, {.resolved_user = "alice", .positionals = {"front-door"}});

			bool ok = true;
			ok &= Expect(result == 1, "append failure returns 1");
			ok &= Expect(context.preflight_calls == 1, "append failure calls preflight callback");
			ok &= Expect(context.capture_calls == 1, "append failure calls capture callback");
			ok &= Expect(context.append_calls == 1, "append failure calls append callback");
			return ok;
		}

	}  // namespace

	auto RunAddCliSuccessTests() -> bool {
		bool ok = true;
		ok &= SuccessfulEnrollmentAppendsExpectedModel();
		ok &= SuccessfulInteractiveFlowPromptsAfterPreflight();
		return ok;
	}

	auto RunAddCliArgumentTests() -> bool {
		bool ok = true;
		ok &= ExplicitEmptyLabelStillPrompts();
		ok &= InteractiveInvalidLabelStopsBeforeCapture();
		ok &= PlainModeSkipsLabelPrompt();
		ok &= YesFlagSkipsLabelPrompt();
		ok &= CommandLabelPreservesCsvCharacters();
		ok &= InvalidLabelStopsBeforeCapture();
		ok &= LongCommandLabelStopsBeforeCapture();
		ok &= InteractiveLabelTruncatesTo24Characters();
		ok &= InteractiveLabelTruncatesOnUtf8Boundary();
		ok &= AppendFailureReturnsError();
		return ok;
	}

}  // namespace howdy::test::add_cli
