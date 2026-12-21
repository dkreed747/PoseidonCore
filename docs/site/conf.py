"""The docs site. Built by `docker build -f docker/Dockerfile --target docs -o build/docs .`"""

import subprocess
import xml.etree.ElementTree as ET
from pathlib import Path

from sphinx.util import logging

HERE = Path(__file__).parent
ROOT = HERE.parents[1]
DOXYGEN = ROOT / "build" / "doxygen"

project = "Poseidon"
release = (ROOT / "VERSION").read_text(encoding="utf-8").strip()
extensions = ["breathe", "sphinx_copybutton"]
nitpicky = True  # a dead :cpp:class: is a warning too
nitpick_ignore_regex = [
    ("cpp:identifier", ".*"),  # but not std:: in a signature
    ("std:ref", ".*_8hpp_source"),  # nor a header's name in a comment: its source is no page
]
html_theme = "furo"
html_title = f"Poseidon {release}"
html_show_copyright = False
html_copy_source = False

breathe_projects = {"forge": str(DOXYGEN / "xml")}
breathe_default_project = "forge"
breathe_default_members = ("members", "undoc-members")
breathe_show_include = False

DOXYGEN.mkdir(parents=True, exist_ok=True)
subprocess.run(
    ["doxygen", "-"],
    input=(HERE / "Doxyfile").read_text(encoding="utf-8") + f"OUTPUT_DIRECTORY = {DOXYGEN}\n",
    text=True,
    cwd=HERE,
    check=True,
)


def every_name_has_a_page(_app, env):
    """A name that Forge gains and no page shows is a warning, which fails the build."""
    shown = {entry[0] for entry in env.get_domain("cpp").get_objects()}
    for compound in ET.parse(DOXYGEN / "xml" / "index.xml").getroot():
        name = compound.findtext("name")
        names = {
            "namespace": [
                f"{name}::{member.findtext('name')}"
                for member in compound.iter("member")
                if member.get("kind") != "enumvalue"
            ],
            "file": [],
            "dir": [],
        }.get(compound.get("kind"), [name])
        for missing in sorted(set(names) - shown):
            logging.getLogger(__name__).warning("no page of docs/site/forge shows %s", missing)


def setup(app):
    app.connect("env-check-consistency", every_name_has_a_page)
