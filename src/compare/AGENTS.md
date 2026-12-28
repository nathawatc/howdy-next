# Compare Process

Take the verdict socket and runtime descriptors before unrelated opens. Test help requests in
protocol mode, partial announcements, closed descriptors, and cleanup on early return. Preserve
the distinction between missing or incompatible models and damaged storage. Flush output before reporting
the verdict. Keep the verdict as the last step before `std::_Exit`.

For hardening changes, check the [startup order](src/processing.cpp) against INV-CMP-ORDER-001.
Keep startup on the calling thread until lockdown. Treat an incomplete tracer scan as failure.
Separate syscall adapters from privilege policy. Test the tracing recheck after credential drop.
Distinguish unsupported filters and architectures from construction or installation failures.
Keep live probes and the unsupported-architecture rebuild alongside the filter tests.
