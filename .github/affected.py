import json
import re
import subprocess
import sys
import tempfile
from pathlib import Path

NO_FINDINGS = re.compile(
    r"(?!\.github/|docker/|CMakePresets\.json).*"
    r"\.(md|rst|png|inc|txt|py|sh|ya?ml|json5?|html|css|svg|tsx?)"
)
BUILD_FILE = re.compile(r"(.*/)?CMakeLists\.txt|.*\.cmake")


def run(*command: str) -> str:
    return subprocess.run(command, check=True, stdout=subprocess.PIPE, text=True).stdout


def git(*arguments: str) -> str:
    return run("git", "-c", "safe.directory=*", *arguments)


def includes(build: Path, root: Path) -> dict[str, set[str]]:
    sources = set(git("ls-files", "*.cpp").splitlines())
    built: dict[str, set[str]] = {}
    for block in run("ninja", "-C", str(build), "-t", "deps").split("\n\n"):
        files = {line.strip().removeprefix(f"{root}/") for line in block.splitlines()[1:]}
        for source in files & sources:
            built.setdefault(source, set()).update(files)
    return built


def commands(build: Path) -> dict[str, set[str]]:
    found: dict[str, set[str]] = {}
    for entry in json.loads((build / "compile_commands.json").read_text()):
        found.setdefault(entry["file"], set()).add(entry["command"])
    return found


def against_base(build: Path, root: Path, included: set[str]) -> tuple[set[str], set[str]]:
    changed = set(git("diff", "--name-only", "--no-renames", "HEAD^1", "HEAD").splitlines())
    with tempfile.TemporaryDirectory() as directory:
        base = Path(directory)
        git("archive", "-o", f"{base}/base.tar", "HEAD^1")
        run("tar", "-xf", f"{base}/base.tar", "-C", str(base))
        run("cmake", "-S", str(base), "--preset", "ci", "-DCMAKE_CXX_CLANG_TIDY=")
        generated = build.relative_to(root)
        for file in included:
            other = base / file
            if (
                Path(file).is_relative_to(generated)
                and other.exists()
                and other.read_bytes() != (root / file).read_bytes()
            ):
                changed.add(file)
        now, before = commands(build), commands(base / generated)
    return changed, {
        source.removeprefix(f"{root}/")
        for source, compiled in now.items()
        if compiled
        != {
            command.replace(str(base), str(root))
            for command in before.get(source.replace(str(root), str(base), 1), set())
        }
    }


def affected(
    changed: set[str], other_command: set[str], built: dict[str, set[str]]
) -> tuple[set[str], str]:
    included = set().union(*built.values())
    for file in sorted(changed - included):
        known = NO_FINDINGS.fullmatch(file) or BUILD_FILE.fullmatch(file)
        if not known and not file.endswith((".cpp", ".proto")):
            return set(built), f"all: what {file} reaches is unknown"
    new_messages = any(file.endswith(".proto") for file in changed)
    return {
        source
        for source, files in built.items()
        if files & changed
        or source in other_command
        or (new_messages and any(file.endswith(".pb.h") for file in files))
    }, "what the PR reaches"


def main() -> None:
    root = Path.cwd()
    build = root / sys.argv[1]
    built = includes(build, root)
    if not built:
        sys.exit(f"{build} has no finished build")
    try:
        chosen, why = affected(*against_base(build, root, set().union(*built.values())), built)
    except (subprocess.CalledProcessError, OSError, ValueError) as error:
        chosen, why = set(built), f"all: {error}"
    print(f"clang-tidy reads {len(chosen)} of {len(built)} sources, {why}", file=sys.stderr)
    print("\n".join(sorted(chosen)))


if __name__ == "__main__":
    main()
