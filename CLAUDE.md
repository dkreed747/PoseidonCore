# Poseidon Core, for agents

- Build and test: `cmake --workflow --preset dev`. Before pushing: `cmake --workflow --preset ci`,
  `git ls-files '*.cpp' '*.hpp' '*.proto' | xargs clang-format -i`, `ruff check` and
  `git ls-files '*.sh' | xargs shellcheck`.
- The page of Poseidon C2, checked, tested and built:
  `docker build -f docker/Dockerfile --target page -o build/page .`
- Tool versions come from the `toolchain` stage of `docker/Dockerfile`. A different local
  clang-format or clang-tidy can disagree with CI, so run checks in that image.
- Package shape: `libs|apps|plugins/<name>/{CMakeLists.txt,include/,src/,tests/}`. Headers only
  in `include/`, tests use GoogleTest and register with CTest.
- Dependencies: a plugin links only `Poseidon::forge`, or a header-only domain such as
  `Poseidon::marine` over it, and `plugins/zenoh` links Zenoh too. Forge links nothing but the
  standard library. Forge and the Core (`libs/`, `apps/*/src`) know no domain: no vehicle's keys or
  types. Third-party libraries are installed in the toolchain image and found with `find_package`.
  Never fetch or vendor.
- The configure checks package shape and dependencies, that `README.md` and
  `docs/architecture.md` list every package, and that Forge and the Core, tests in `libs/` too,
  name no domain (use `example.Point`): `cmake/rules.cmake`, which also holds who may link what.
- Rules: simple patterns, the best part is no part, small amounts of high-quality code. One
  feature per PR, under 1000 changed lines, every check green.
- The only comments in code are URLs and the markers a tool reads (`NOLINT`, `docs:`), with no
  reason beside them. Names, types and tests carry the meaning, and a known gap is an issue. Older
  comments go when their file is next changed. Exempt is the reference text in Forge's public
  headers and `triton.proto`, which the docs site shows.
- An ADR shows the journey: what was tried, what did not work, what was decided next. No row or
  default is a hard rule. Try ideas and test them. Where building shows a better way, change the
  row and keep what it replaces. A larger change goes to Devon first.
- The second bug of the same kind stops the patching: look for the architectural fix.
- Work starts from a GitHub issue and a PR closes it: `CONTRIBUTING.md` has the flow, the reviews
  and the merge labels.
