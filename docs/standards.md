# Engineering standards

Rules for anyone changing process, signal, timing or interface code. They apply to all three services.


- Target Linux/POSIX for the judge and a pinned xv6-riscv checkout for the kernel exercise. Use the Windows workspace for documentation where appropriate. Run process, signal and FIFO acceptance checks on Linux. The build tool, Qt version and compiler/interpreter versions need team agreement.
- Keep C/C++ process paths direct. After fork in a multithreaded process, restrict child-side work to reviewed operations suitable before exec. Construct arguments in the parent, use argument arrays, separate diagnostics from control output, and close unrelated descriptors across exec. Use named constants for measured defaults.
- Make cancellation, child ownership, workspace ownership and shared-data locking explicit. Keep filesystem I/O, waits, blocking writes, and Qt work outside signal handlers. Keep the GUI responsive with event-driven QProcess handling.
- Use monotonic timing for deadlines and queue metrics. State every measured unit, keep the raw observations, and record the command, workload, seed, software versions and machine details for experiment reproduction.
- Keep mandatory tests and experimental tools separable. Use controlled synthetic submissions for demonstrations and keep hidden inputs, expected output and private paths out of inappropriate GUI views.
- Review protocol, lifecycle and path changes with all affected owners. Record the decision and update the contract fixtures before merging interface changes. New software dependencies and toolchain choices require agreement.

## C++ code

- Use C++17 and the standard library first.
- Write `using namespace std;` in `.cpp` files after the includes. Do not write it in headers. Use `std::` in headers.
- Keep modules: one `.hpp` and one `.cpp` for each responsibility, with `#pragma once`.
- Include in each file only what that file uses. Do not add one header that includes every library.
- If the build becomes slow, use CMake `target_precompile_headers`.
- Use RAII and `const`. Prefer `string`, `vector` and smart pointers to raw memory.
