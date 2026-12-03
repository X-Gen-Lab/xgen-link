"""Build the Chinese protocol reference and its reviewed English catalogue."""
project = "XGen Link"
author = "X-Gen Lab"
release = "1.0.0"
extensions = ["myst_parser"]
source_suffix = {".md": "markdown"}
root_doc = "index"
language = "zh_CN"
locale_dirs = ["../locale/"]
gettext_compact = False
gettext_location = False
html_theme = "alabaster"
exclude_patterns = ["_build"]
