"""Build the Chinese handbook and its reviewed English catalogue."""

import os
from pathlib import Path

from breathe.directives.file import DoxygenFileDirective
from docutils import nodes

project = "XGen Link"
author = "X-Gen Lab"
extensions = ["myst_parser", "breathe"]
source_suffix = {".md": "markdown"}
root_doc = "index"
language = "zh_CN"
locale_dirs = ["../locale/"]
gettext_compact = False
gettext_location = False
html_theme = "alabaster"
html_static_path = ["_static"]
html_css_files = ["handbook.css"]
templates_path = ["_templates"]
exclude_patterns = ["_build"]

breathe_default_project = "XLink"
breathe_projects = {
    "XLink": os.environ.get("XLINK_DOCS_XML", str(Path(__file__).resolve().parents[2] / "build/doxygen/xml"))
}
breathe_domain_by_extension = {"h": "c"}
breathe_show_include = False
# Standard C typedefs come from the target compiler.
nitpick_ignore = [("c:identifier", name) for name in (
    "size_t", "int32_t", "int64_t", "uint8_t", "uint16_t", "uint32_t", "uint64_t", "uintptr_t",
)]


class PublicHeader(DoxygenFileDirective):
    """Publish declarations from the same SDK XML in both language editions."""

    def run(self):
        if self.env.app.builder.name == "gettext":
            return []
        result = super().run()
        for element in result:
            for rubric in element.findall(nodes.rubric, include_self=True):
                if "breathe-sectiondef-title" in rubric["classes"]:
                    # Breathe reuses its "Functions" and "Public Members" IDs for every file.
                    rubric["ids"].clear()
        return result


def setup(app):
    app.add_directive("public-header", PublicHeader)
