#pragma once

#include "prompt/conversation_restore.hpp"

#include <array>
#include <string>

auto ExpectCtrlCAbortsPromptAndRestoresTerminal() -> bool;
auto ExpectDispatchRejectsInvalidState() -> bool;
auto ExpectOriginalConversationRestored() -> bool;
auto ExpectRestoreHandlesNullPam() -> bool;
auto ExpectRestoreResult(std::array<int, 3>                    pam_set_results,
                         howdy::pam::ConversationRestoreResult expected, const std::string &message)
    -> bool;
auto ExpectDispatchThrowCleanup(int throw_mode, const std::string &message) -> bool;
auto ExpectDestroyedInstalledNativeWrapperFailsClosed() -> bool;
auto ExpectNativeTerminalEligibility() -> bool;
auto ExpectNativeTerminalAliases() -> bool;
auto ExpectBackgroundTerminalSetupDoesNotSpin() -> bool;
auto ClosedStdinPreservedWithTerminalStdout() -> bool;
auto ClosedStdoutPreservedWithTerminalStdin() -> bool;
auto ClosedStderrPreservedWithTerminalStdin() -> bool;
auto ClosedStdinStdoutPreservedWithTerminalStderr() -> bool;
auto ClosedAllStdioRemainClosed() -> bool;
auto TtyNormalizationFailurePreservesClosedStdin() -> bool;
auto TtySymlinkIntoDevIsCanonicalized() -> bool;
auto ExpectPamTtyResolution() -> bool;
auto ExpectPtyResolution() -> bool;
auto TestPamTtyFifo() -> int;
auto CheckTerminalPrerequisite(bool require_alias) -> int;
auto ExpectPreOpenStdioTtyGate() -> bool;
auto AbortPipeCreationFailureIsTransactional() -> bool;
auto AbortPipeFirstNormalizationFailureIsTransactional() -> bool;
auto AbortPipeSecondNormalizationFailureIsTransactional() -> bool;
auto ExpectInvalidPamTtyIsUnavailable() -> bool;
auto ExpectAbortRequestUnblocksWithoutPipeWakeup() -> bool;
auto ExpectPromptInputAfterPriorAbortFailsClosed() -> bool;
auto ExpectPtyHangupAbortsPrompt() -> bool;
auto ExpectPollEintrWithoutAbortDoesNotAbortPrompt() -> bool;
auto ExpectPollEintrWithAbortFailsClosed() -> bool;
auto ExpectReadEintrRetriesAndAcceptsInput() -> bool;
auto ExpectReadEintrWithAbortFailsClosed() -> bool;
auto ExpectReadZeroAbortsPrompt() -> bool;
auto ExpectReadEagainRetriesAndAcceptsInput() -> bool;
auto ExpectReadEagainWithAbortFailsClosed() -> bool;
auto ExpectRestoreEintrRetriesAndRestores() -> bool;
auto ExpectNativeMessageStyles() -> bool;
auto ExpectNativePromptInputEdges() -> bool;
auto ExpectKernelLineEditing() -> bool;
auto ExpectAbortDuringStoppedOutputDoesNotHang() -> bool;
auto ExpectOversizedPromptFailsClosed() -> bool;
auto ExpectRestoreFailureFailsClosed() -> bool;
auto ExpectPromptExceptionRestoresTerminalAndRecordsRestoreFailure() -> bool;
