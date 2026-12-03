/*
 * crash_handler.hpp
 * -----------------------------------------------------------------------------
 * Minimal, allocation-free Vectored Exception Handler used to diagnose the
 * recurring prototypef crash in VCRUNTIME140!memcpy (fault offset 0x161ee).
 *
 * On a fatal exception it appends the faulting CONTEXT (registers) and a scan of
 * the faulting thread's stack (module + RVA for every code-looking dword) to
 * prototype_crash.log, then lets normal exception handling continue.
 *
 * Diagnostic only; never throws, never allocates, never uses the CRT heap.
 * -----------------------------------------------------------------------------
 */
#pragma once

#include <cstddef>

namespace bridge {
namespace crash {

// Installs the process-wide VEH. Idempotent. Safe to call from DllMain.
void install();

// Registers a code range whose access violations are EXPECTED (SEH memory probes
// such as readU32At). Faults inside these ranges are not written to the crash
// log, so a genuine fatal fault stays findable. Idempotent.
void addIgnoredRange(const void* begin, std::size_t len);

}  // namespace crash
}  // namespace bridge
