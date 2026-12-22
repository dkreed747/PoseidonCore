"""The docs site. Built by `docker build -f docker/Dockerfile --target docs -o build/docs .`"""

import re
import subprocess
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

from sphinx.util import logging

HERE = Path(__file__).parent
sys.path.insert(0, str(HERE))
from triton_reference import reference

ROOT = HERE.parents[1]
DOXYGEN = ROOT / "build" / "doxygen"

project = "Poseidon"
LICENSE = (ROOT / "LICENSE").read_text(encoding="utf-8")
# In every page's footer, where Furo links it to copyright.rst.
copyright = re.search(r"Copyright \(c\) (.+)", LICENSE)[1] + ", MIT License"
release = (ROOT / "VERSION").read_text(encoding="utf-8").strip()
extensions = ["breathe", "sphinx_copybutton"]
smartquotes = False  # a quote in a comment is code to paste
nitpicky = True  # a dead :cpp:class: is a warning too
nitpick_ignore_regex = [
    ("cpp:identifier", ".*"),  # but not std:: in a signature
    ("std:ref", ".*_8hpp_source"),  # nor a header's name in a comment: its source is no page
]
html_theme = "furo"
html_title = f"Poseidon {release}"
html_theme_options = {
    "footer_icons": [
        {
            "name": "Poseidon on GitHub",
            "url": "https://github.com/dkreed747/PoseidonCore",
            "html": "Poseidon on GitHub",
            "class": "",
        }
    ]
}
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

# docs/site/client/reference.rst includes it.
(ROOT / "build" / "triton.rst").write_text(
    reference(ROOT / "libs" / "triton" / "proto", ROOT / "build" / "triton"), encoding="utf-8"
)


def every_name_has_a_page(_app, env):
    """A name that Forge gains and no page shows is a warning, which fails the build.

    Compared by Doxygen's id, which Breathe leaves as a label, so an overload counts by itself.
    """
    shown = env.get_domain("std").anonlabels
    for compound in ET.parse(DOXYGEN / "xml" / "index.xml").getroot():
        # A class shows its own members. A namespace's names, and a file's macros, are each asked.
        holder = compound.get("kind") in ("namespace", "file", "dir")
        for entry in compound.iter("member") if holder else [compound]:
            if entry.get("kind") != "enumvalue" and entry.get("refid") not in shown:
                name = f"{compound.findtext('name')}: {entry.findtext('name')}"
                logging.getLogger(__name__).warning("no page of docs/site/forge shows %s", name)


def setup(app):
    app.connect("env-check-consistency", every_name_has_a_page)
