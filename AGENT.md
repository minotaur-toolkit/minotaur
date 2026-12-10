# Minotaur development notes

- Read [README.md](README.md) for supported dependencies and build commands.
- Z3 5.5.0 is the only supported solver; its exact source pin is in
  `pinned-deps.env`. Keep CI, Docker and CMake using this file.
- LLVM and Alive2 are selected together for each CI run. Keep both revisions in
  the LLVM cache key. See [docs/ci.md](docs/ci.md).
- Preserve the concrete Alive2 verification after constant synthesis. Search
  heuristics may relax constraints; they cannot authorize an invalid rewrite.
- Use `alive-tv` for LLVM source/target validation and `ninja check` for the
  complete suite. Do not weaken a regression to accept an unverified rewrite.
- Do not flush an existing Redis database as part of a build or test. Use a
  separate server or UNIX socket for tests that mutate cache entries.
- [The exact-sdiv note](exact-sdiv-unsigned-compare-report.md) records a fold
  observed with LLVM 21.1.7, not a claim about current LLVM.
