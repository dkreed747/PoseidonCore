# ADR 0018: The toolchain image, the sanitizers and the headless demo

Dec 15, 2026 · @Devon Reed · status: built. Agents made these calls while prototyping and Devon has not reviewed them, but for those marked **D**, which are his

| # | Decision | Why |
| --- | --- | --- |
| 1 | Protobuf 3.21 from Ubuntu, the full runtime | `find_package` finds it, and the tests need descriptors |
| 2 | Zenoh: the released `zenoh-c` archive unpacked into `/usr/local`, and `zenoh-cpp`'s headers from its tag. `ARG ZENOH` pins both | Ubuntu has no package. Building `zenoh-c` needs a Rust toolchain in the image |
| 3 | Generated code is compiled without warnings or clang-tidy | It is protoc's, not ours |
| 4 | One preset, `asan`, carries AddressSanitizer and UndefinedBehaviorSanitizer, in a CI job of its own. A `tsan` preset and job beside it | They run together. In line a second build would double the wait |
| 5 | A finding aborts: the test preset sets `abort_on_error=1`, and an undefined-behavior finding ends the process | A sanitizer exits 1 by default, which a test of a refusal expects. A process that dies of a signal fails either way |
| 6 | The whole suite runs under both, the two-process tests too | The Core that `api_tests` and `cli_tests` spawn is the instrumented one |
| 7 | `tsan.supp` silences Zenoh inside `libzenohc.so` with `called_from_lib` and `thread`, never `race` | Zenoh ships prebuilt, so the sanitizer sees half its locking. `race:` would hide a race in Poseidon code on a Zenoh thread. A closure made on one thread and called by Zenoh on another would report a false race: `hand_over` in `api.cpp` takes a lock at each step, which the sanitizer sees |
| 8 | `poseidon-core <mission> <track.csv> [<platform>]` flies one mission headless, as fast as the machine, and exits with its result | The smallest Core that runs a saved mission, and CI's flight |
| 9 | The track is CSV written by the event sink: time, the tracked key, the ID and type of the running leaf | The sink already sees all three |
| 10 | `demo_tests` holds the recorded track against the mission file: waypoints reached, Drift carried out and driven back, Loiter near its circle | "Mission succeeded" is also what a Timeout over a broken behavior prints |
| 11 | The plot is a Python script in a `demo` image stage. It reads the mission too. The demo folder is mounted, and CI builds the image with the others | matplotlib adds 490 MB the runtime image should not carry. Edit the mission, run again, no rebuild |
| 12 | The picture is committed as `docs/demo-track.png` | The README shows it. The simulator is deterministic, so CI's artifact is the same picture |
| 13 | The docs site is Sphinx in a `docs` image stage of its own, from Ubuntu's packages | No other image grows, and one command builds the site. Sphinx is Devon's pick (**D**) |
| 14 | Doxygen and Breathe read the reference from Forge's plain `//` comments, through a filter (`docs/site/doc_comments.py`). A Forge name, macro or overload on no page fails the build | The headers stay as they are, and stay the only copy |
| 15 | A page holds no code of its own: it shows marked parts (`docs: <name>` to `docs: end <name>`) of files that CI builds and runs | An example cannot go stale |
| 16 | The published images carry the license texts of `libzenohc.so`, read at image build from the sources that Zenoh's lock file names. The workbench has no ruff | Zenoh's archive has no license text, and about 300 Rust crates are compiled into the library. Ruff's archive has none either, and a plugin does not need ruff |
| 17 | The API reference is made from `triton.proto` as `protoc` describes it, by `docs/site/triton_reference.py`. An operation that no comment introduces by its key fails the build. A message without a comment shows as such | The file stays as it is, and stays the only copy. Doxygen reads no `.proto` |
| 18 | The Python client of the docs site is run by `demo/client/run.sh`, which installs Zenoh and `protoc` with pip, at pinned versions, in a virtual environment. `demo/live.sh` runs it in CI | CI does what the reader does, and no image grows |
| 19 | The C++ client uses the generated messages and Zenoh directly, not `libs/triton_zenoh`, and `demo/client/cpp/run.sh` builds it in the workbench image | An installed client library would be a public interface, and nobody has asked for one |
| 20 | The image build takes `libs/`, `plugins/` and `apps/`, not `demo/`, `deploy/` or `docs/`. The tests that need those, `api_tests` and `cli_tests` among them, run in the `test` stage, which no image comes from. CI builds it on every PR, and a release before it publishes | They are a reader's to edit: an edit built the whole Core again, and a changed mission failed its tests, so there was no image |

What it leaves out: #130.
