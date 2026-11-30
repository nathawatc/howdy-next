#pragma once

#include <ostream>

namespace howdy::native {

	inline constexpr auto kAllFramesTooDarkMessage =
	    "All frames were too dark; check dark_threshold";

	// The report enrollment and compare print when every captured frame was too dark.
	inline void WriteDarknessReport(std::ostream &stream, double average, double threshold) {
		stream << kAllFramesTooDarkMessage << '\n'
		       << "Average darkness: " << average << ", Threshold: " << threshold << '\n';
	}

}  // namespace howdy::native
