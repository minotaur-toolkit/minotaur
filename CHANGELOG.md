# Release notes

## 1.0

- Port Minotaur to current LLVM 24 and Alive2 APIs, including branch instructions,
  intrinsic construction and floating-point constants.
- Require Z3 5.5.0 and share its exact source revision across CI and Docker.
- Re-verify synthesized constants with Alive2, including undef, poison and NaN
  behavior. Preserve verifier state correctly across repeated calls.
- Add deeper integer and vector-reduction synthesis, `icmp samesign` support,
  floating-point domain analysis and improved rewrite ordering.
- Avoid quadratic duplicate filtering during deep synthesis.
- Apply whole-function (`-minotaur-no-slice`) rewrites to the emitted function.
- Compute native machine costs in process with LLVM MCA.
- Provide Python Redis tools with cache versioning, source provenance and worker
  timeouts. Keep newly extracted cuts pending and preserve processed results
  during later extraction.
- Test Linux and Intel macOS using reusable LLVM SDKs built with RTTI and
  exceptions. CI follows LLVM and Alive2 upstream together; either revision
  changing invalidates the SDK cache.
- Build Docker images from the current checkout and support release source
  archives without Git metadata.

Local builds use the LLVM and Alive2 commits recorded in `.github/llvm-revision`
and `.github/alive2-revision`. CI records its resolved pair in job summaries and
SDK manifests. Z3 remains fixed at 5.5.0.
