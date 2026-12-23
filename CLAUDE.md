# Poseidon Core, for agents

- Build and test: `cmake --workflow --preset dev`. Before pushing: `cmake --workflow --preset ci`,
  `git ls-files '*.cpp' '*.hpp' '*.proto' | xargs clang-format -i`, `ruff check` and
  `git ls-files '*.sh' | xargs shellcheck`.
- Tool versions come from the `toolchain` stage of `docker/Dockerfile`. A different local
  clang-format or clang-tidy can disagree with CI, so run checks in that image.
- Package shape: `libs|apps|plugins/<name>/{CMakeLists.txt,include/,src/,tests/}`. Headers only
  in `include/`, tests use GoogleTest and register with CTest.
- Dependencies: a plugin links only `Poseidon::forge`, or a header-only domain such as
  `Poseidon::marine` over it. Forge links nothing but the standard library. Forge and the Core
  (`libs/`, `apps/*/src`) know no domain: no vehicle's keys or types. Third-party libraries are
  installed in the toolchain image and found with `find_package`. Never fetch or vendor.
- The configure checks package shape and dependencies, that `README.md` and
  `docs/architecture.md` list every package, and that Forge and the Core, tests in `libs/` too,
  name no domain (use `example.Point`): `cmake/rules.cmake`, which also holds who may link what.
- Rules: simple patterns, the best part is no part, small amounts of high-quality code. One
  feature per PR, under 1000 changed lines, every check green.
- New code has no comments: names, types and tests carry the meaning, and a known gap is an issue.
  Exempt are the reference texts in Forge's public headers and `triton.proto`, which the docs site
  shows, and what a tool reads (`NOLINT`, `docs:` markers).
- No ADR row or default is a hard rule. Where one hurts, say how and propose the change. A larger
  one goes to Devon first.
- The second bug of the same kind stops the patching: find the root cause.
- Work starts from a GitHub issue and a PR closes it: `CONTRIBUTING.md` has the flow, the reviews
  and the merge labels.
