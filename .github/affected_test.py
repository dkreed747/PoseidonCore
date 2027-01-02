import unittest

from affected import affected

BUILT = {
    "libs/a/src/a.cpp": {"libs/a/src/a.cpp", "libs/a/include/a.hpp"},
    "libs/b/src/b.cpp": {"libs/b/src/b.cpp", "libs/a/include/a.hpp", "build/ci/wire.pb.h"},
    "libs/c/src/c.cpp": {"libs/c/src/c.cpp"},
}
A, B, C = BUILT


class Affected(unittest.TestCase):
    def reads(self, changed: str, sources: set[str], other_command: tuple[str, ...] = ()) -> None:
        self.assertEqual(affected(set(changed.split()), set(other_command), BUILT)[0], sources)

    def test_a_source_and_whatever_includes_a_header(self) -> None:
        self.reads(A, {A})
        self.reads("libs/a/include/a.hpp", {A, B})
        self.reads("build/ci/wire.pb.h", {B})

    def test_a_message_changes_its_generated_header(self) -> None:
        self.reads("libs/wire/proto/wire.proto", {B})

    def test_a_build_file_counts_by_the_commands_it_changes(self) -> None:
        self.reads("libs/c/CMakeLists.txt cmake/rules.cmake", set())
        self.reads("libs/c/CMakeLists.txt", {C}, other_command=(C,))

    def test_nothing_is_read_for_what_no_finding_comes_from(self) -> None:
        self.reads("README.md demo/mission.yaml demo/live.sh docs/site/conf.py", set())
        page = "index.html public/icon.svg src/map.css src/map.ts src/map.tsx"
        self.reads(" ".join(f"apps/c2/page/{file}" for file in page.split()), set())

    def test_all_are_read_when_the_reach_is_unknown(self) -> None:
        for file in (
            ".clang-tidy",
            "libs/a/.clang-tidy",
            "docker/Dockerfile",
            "CMakePresets.json",
            ".github/affected.py",
            ".github/workflows/ci.yml",
            "libs/a/include/deleted_or_unused.hpp",
            "libs/a/src/table.def",
        ):
            with self.subTest(file):
                self.reads(f"{A} {file}", set(BUILT))


if __name__ == "__main__":
    unittest.main()
