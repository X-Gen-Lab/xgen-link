#!/usr/bin/env python3
"""Build and verify one publishable handbook from the sources and installed SDK interface."""

import argparse
import fcntl
from hashlib import file_digest
from html import escape
from html.parser import HTMLParser
import json
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
from urllib.parse import unquote, urlsplit
from urllib.request import urlopen
import xml.etree.ElementTree as ET

from babel.messages.pofile import read_po


def install_doxygen(lock, install):
    if platform.system() != "Linux" or platform.machine() != "x86_64":
        raise SystemExit("The locked Doxygen download is for Linux x86_64")
    install.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=install.parent) as directory:
        archive = Path(directory) / lock["filename"]
        with urlopen(lock["url"], timeout=60) as source, archive.open("wb") as target:
            shutil.copyfileobj(source, target)
        with archive.open("rb") as stream:
            if archive.stat().st_size != lock["size"] or file_digest(stream, "sha256").hexdigest() != lock["sha256"]:
                raise SystemExit("Doxygen download differs from dependencies/docs-tools.lock.json")
        binary = Path(directory) / "doxygen"
        with tarfile.open(archive) as bundle:
            with bundle.extractfile(lock["archive_root"] + "/bin/doxygen") as src, binary.open("wb") as dst:
                shutil.copyfileobj(src, dst)
        binary.chmod(0o755)
        binary.replace(install)


def doxygen_tool(root, install):
    lock = json.loads((root / "dependencies/docs-tools.lock.json").read_text())["doxygen"]
    if install:
        install = install.resolve()
        install_doxygen(lock, install)
    executable = install or os.environ.get("XLINK_DOXYGEN") or shutil.which("doxygen")
    if not executable:
        raise SystemExit("Set XLINK_DOXYGEN or use --install-doxygen build/ci/doxygen")
    version = subprocess.check_output([executable, "--version"], text=True).split()[0]
    if version != lock["version"]:
        raise SystemExit(f"Expected Doxygen {lock['version']}, found {version}")
    return executable


def sdk_reference(root, scratch, doxygen):
    build = scratch / "build"
    prefix = scratch / "sdk"
    subprocess.run(["cmake", "-S", root, "-B", build, "-DCMAKE_INSTALL_INCLUDEDIR=include",
                    "-DXLINK_PROFILE=full", "-DXLINK_BUILD_EXAMPLES=ON"], check=True)
    cache = (build / "CMakeCache.txt").read_text()
    [version] = re.findall(r"^CMAKE_PROJECT_VERSION:STATIC=(\S+)$", cache, re.M)
    subprocess.run(["cmake", "--build", build, "--parallel", "4"], check=True)
    quickstart = (root / "docs/zh/quickstart.md").read_text()
    outputs = re.findall(r"^```text\n(.*?)^```$", quickstart, re.S | re.M)
    for example in ("runtime/xlink_runtime_demo", "local/xlink_kernel_local", "xlink_transport_schedule", "xlink_messaging_demo",
                    "xlink_routed_rpc", "xlink_gateway_rpc", "xlink_trusted_sample"):
        actual = subprocess.check_output([build / "examples" / example], text=True)
        if actual not in outputs:
            raise SystemExit(f"Quick start output differs from {example}:\n{actual}")
    system = subprocess.check_output([build / "examples/xlink_system_demo"], text=True)
    for section in (Path("guide"), Path("guide/en")):
        text = (root / "docs" / section / "system.md").read_text()
        if system not in re.findall(r"^```text\n(.*?)^```$", text, re.S | re.M):
            raise SystemExit(f"{section}/system.md: example output differs:\n{system}")
    output = scratch / "robot"
    lines = subprocess.check_output([sys.executable, root / "examples/robot/run.py",
                                     "--build", build, "--output", output], text=True).splitlines()
    if len(lines) < 2 or lines[-1] != str(output / "trace.json"):
        raise SystemExit("The reference deployment did not report its trace")
    summary = "\n".join(lines[:-1]) + "\n"
    for manuscript in ("m7-deployment.md", "en/m7-deployment.md"):
        page = (root / "docs/specification" / manuscript).read_text()
        if summary not in re.findall(r"^```text\n(.*?)^```$", page, re.S | re.M):
            raise SystemExit(f"{manuscript}: output differs from the robot deployment:\n{summary}")
    generated = scratch / "generated"
    subprocess.run([sys.executable, root / "tools/config/xlink_config.py",
                    root / "examples/generated/deployment.yaml", "--output", generated], check=True)
    manifest = json.loads((generated / "manifest.json").read_text())
    studio = json.loads((generated / "studio.json").read_text())
    if manifest["studio"]["path"] != "studio.json" or studio["revision"] != manifest["name"]:
        raise SystemExit("The documented deployment and its Studio project disagree")
    subprocess.run(["cmake", "--install", build, "--prefix", prefix], check=True)
    generated_example = scratch / "generated-example"
    subprocess.run(["cmake", "-S", root / "examples/generated", "-B", generated_example,
                    f"-DXLINK_GENERATED_DIR={generated}", f"-DCMAKE_PREFIX_PATH={prefix}"], check=True)
    subprocess.run(["cmake", "--build", generated_example, "--parallel", "4"], check=True)
    result = subprocess.check_output([generated_example / "xlink_generated_demo"], text=True)
    for language in ("", "en"):
        manuscript = root / "docs" / "guide" / language / "configuration.md"
        if result not in re.findall(r"^```text\n(.*?)^```$", manuscript.read_text(), re.S | re.M):
            raise SystemExit(f"{manuscript}: output differs from the generated application:\n{result}")
    strict = scratch / "generated-system"
    subprocess.run([sys.executable, root / "tools/config/xlink_config.py",
                    root / "examples/generated/deployment_v4.yaml", "--output", strict,
                    "--target-cc", "controller=cc", "--target-cc", "console=cc"], check=True)
    subprocess.run(["cmake", "-S", root / "examples/generated", "-B", generated_example,
                    f"-DXLINK_GENERATED_DIR={strict}", f"-DCMAKE_PREFIX_PATH={prefix}"], check=True)
    subprocess.run(["cmake", "--build", generated_example, "--parallel", "4"], check=True)
    result = subprocess.check_output([generated_example / "xlink_generated_demo"], text=True)
    for language in ("", "en"):
        manuscript = root / "docs" / "guide" / language / "deployment.md"
        if result not in re.findall(r"^```text\n(.*?)^```$", manuscript.read_text(), re.S | re.M):
            raise SystemExit(f"{manuscript}: output differs from the generated system:\n{result}")
    include = prefix / "include"
    headers = include / "xlink"
    installed = {p.relative_to(headers).as_posix() for p in headers.rglob("*.h")}
    documented = re.findall(r"^```\{public-header\} (\S+)$", (root / "docs/zh/api.md").read_text(), re.M)
    if sorted(installed) != sorted(documented) or not installed:
        raise SystemExit(f"Installed headers {sorted(installed)} differ from API reference {sorted(documented)}")
    doxy = scratch / "doxygen"
    settings = (root / "Doxyfile").read_text() + (
        f'\nOUTPUT_DIRECTORY = "{doxy}"\nINPUT = "{headers}"\nINCLUDE_PATH = "{include}"\n'
        f'STRIP_FROM_PATH = "{include}"\nPROJECT_NUMBER = {version}\nGENERATE_HTML = NO\nWARN_AS_ERROR = YES\n'
    )
    subprocess.run([doxygen, "-"], cwd=root, input=settings, text=True, check=True)
    return doxy / "xml", version


def check_translations(source, catalogues, templates):
    def names(directory, pattern):
        return {p.relative_to(directory).with_suffix("") for p in directory.rglob(pattern)}

    pages = names(source, "*.md")
    if names(catalogues, "*.po") != pages:
        raise SystemExit("English catalogues must match all Chinese source pages")
    for page in sorted(pages):
        with (templates / page.with_suffix(".pot")).open("rb") as f:
            expected = {m.id for m in read_po(f) if m.id}
        with (catalogues / page.with_suffix(".po")).open("rb") as f:
            actual = {m.id for m in read_po(f, locale="en") if m.id and m.string and not m.fuzzy}
        if expected != actual:
            raise SystemExit(f"{page}: incomplete or stale English strings {expected ^ actual}")


def edition_source(root, destination, edition):
    """Mount shared guides, reference and evidence at matching edition URLs."""
    tree = root / "docs"
    data = (root / "tests/research/m1", root / "tests/resources")
    vectors = root / "tests/vectors"
    shutil.copytree(tree / "zh", destination, ignore=shutil.ignore_patterns("__pycache__"))
    locations = {}
    for section in ("guide", "architecture", "specification", "reference", "qualification", "adr"):
        directory = tree / section
        primary = {p.name for p in directory.glob("*.md")}
        translated = {p.name for p in (directory / "en").glob("*.md")}
        if primary != translated or "README.md" not in primary:
            raise SystemExit(f"{directory}: bilingual chapter sets differ or have no index")
        for name in primary:
            page = Path(section, name)
            locations[directory / name] = ("zh", page)
            locations[directory / "en" / name] = ("en", page)

    def project_link(match, original, page):
        label, href = match[1], urlsplit(match[2])
        if href.scheme or href.netloc or not href.path:
            return match[0]
        target = (original.parent / unquote(href.path)).resolve()
        fragment = "#" + href.fragment if href.fragment else ""
        if target in locations:
            language, target_page = locations[target]
            if language != edition:
                # The other edition is a sibling HTML build, outside this Sphinx source tree.
                url = os.path.relpath(Path(language, target_page.with_suffix(".html")),
                                      Path(edition, page.parent))
                return f'<a href="{escape(url + fragment)}">{escape(label)}</a>'
        elif target.is_relative_to(tree / "zh") and target.suffix == ".md" and target.is_file():
            target_page = target.relative_to(tree / "zh")
            if href.fragment:
                return f"{{ref}}`{label} <{href.fragment}>`"
        elif target.is_file() and (
            target.is_relative_to(tree)
            or (target.is_relative_to(vectors) and target.suffix in (".json", ".py"))
            or (target.suffix == ".json" and any(target.is_relative_to(d) for d in data))
        ):
            target_page = target.relative_to(tree if target.is_relative_to(tree) else root)
            asset = destination / target_page
            asset.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(target, asset)
        elif target.is_relative_to(root) and target.exists():
            path = target.relative_to(root).as_posix()
            view = "tree" if target.is_dir() else "blob"
            return f"[{label}](https://github.com/X-Gen-Lab/xgen-link/{view}/main/{path}{fragment})"
        else:
            raise SystemExit(f"{original}: missing local specification link {match[2]}")
        return f"[{label}]({os.path.relpath(target_page, page.parent)}{fragment})"

    for original, (language, page) in locations.items():
        if language == edition:
            target = destination / page
            target.parent.mkdir(exist_ok=True)
            target.write_text(re.sub(r"\[([^\]\n]+)\]\(([^)\s]+)\)",
                                     lambda m: project_link(m, original, page), original.read_text()))

    spec = destination / "specification"
    chapters = sorted(p.stem for p in spec.glob("[0-9]*.md"))
    history = [f"/specification/{p.stem}" for p in sorted(spec.glob("m[1-7]-*.md"))]
    children = {
        "guide": ["/quickstart", "configuration", "system", "deployment", "links", "/porting"],
        "specification": chapters,
        "reference": ["/api"],
        "qualification": ["sdk4", "hil", "/next", *history],
        "adr": ["sdk4"],
    }
    for section, pages in children.items():
        with (destination / section / "README.md").open("a") as f:
            f.write("\n```{toctree}\n:hidden:\n\n" + "\n".join(pages) + "\n```\n")
    return destination


class Page(HTMLParser):
    """Record destinations exactly as a static HTTP server will receive them."""

    def __init__(self):
        super().__init__()
        self.anchors = set()
        self.links = []

    def handle_starttag(self, tag, attrs):
        attrs = dict(attrs)
        anchor = attrs.get("id")
        if anchor:
            if anchor in self.anchors:
                raise ValueError(f"duplicate anchor #{anchor}")
            self.anchors.add(anchor)
        attributes = ("href", "src", "data") if tag == "object" else ("href", "src")
        for attribute in attributes:
            if attrs.get(attribute):
                self.links.append(attrs[attribute])


def check_site(output, xml):
    pages = {}
    for path in output.rglob("*.html"):
        page = Page()
        try:
            page.feed(path.read_text(encoding="utf-8"))
            page.close()
        except ValueError as error:
            raise SystemExit(f"{path}: {error}") from error
        pages[path] = page
    for path, page in pages.items():
        for link in page.links:
            url = urlsplit(link)
            if url.scheme or url.netloc:
                continue
            target = (path.parent / unquote(url.path)).resolve() if url.path else path
            if target.is_dir():
                target /= "index.html"
            if not target.is_relative_to(output) or not target.is_file():
                raise SystemExit(f"{path}: missing local target {link}")
            if url.fragment and target in pages and unquote(url.fragment) not in pages[target].anchors:
                raise SystemExit(f"{path}: missing local anchor {link}")
    functions = {"c." + fn.findtext("name") for fn in
                 ET.parse(xml / "index.xml").findall("./compound[@kind='file']/member[@kind='function']")}
    if not functions:
        raise SystemExit("Doxygen produced no public C functions")
    for language in ("zh", "en"):
        missing = functions - pages[output / language / "api.html"].anchors
        if missing:
            raise SystemExit(f"{language}: missing public C declarations {sorted(missing)}")
    print(f"Verified {len(pages)} HTML pages in total, with {len(functions)} public functions in each edition")


def publish(site, output, previous):
    # Only the two generated editions and their entry point belong to the handbook.
    # Other contents of an existing output directory always belong to the caller.
    names = ("zh", "en", "index.html")
    managed = set()
    for name in ("zh", "en"):
        edition = output / name
        inventory = edition / "objects.inv"
        if inventory.is_file():
            with inventory.open("rb") as stream:
                stream.readline()
                if stream.readline().strip() == b"# Project: XGen Link":
                    managed.add(name)
        if name not in managed and edition.exists() and (not edition.is_dir() or any(edition.iterdir())):
            raise SystemExit(f"Output contains an unrelated {name}; choose a dedicated directory")
    landing = output / "index.html"
    if landing.exists() and (not landing.is_file() or managed != {"zh", "en"}):
        raise SystemExit("Output contains an unrelated index.html; choose a dedicated directory")
    previous.mkdir()
    moved, installed = [], []
    try:
        for name in names:
            destination = output / name
            if destination.exists():
                destination.rename(previous / name)
                moved.append(name)
            (site / name).rename(destination)
            installed.append(name)
    except BaseException:
        for name in reversed(installed):
            (output / name).rename(site / name)
        for name in reversed(moved):
            (previous / name).rename(output / name)
        raise


def build(root, output, install):
    source = root / "docs/zh"
    subprocess.run([sys.executable, root / "tests/vectors/check.py"], check=True)
    tool = doxygen_tool(root, install)
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".xlink-handbook-", dir=output) as directory:
        scratch = Path(directory)
        site = scratch / "site"
        xml, version = sdk_reference(root, scratch, tool)
        env = {**os.environ, "XLINK_DOCS_XML": str(xml)}
        sphinx = [sys.executable, "-m", "sphinx", "-q", "-W", "--keep-going", "-E", "-a",
                  "-D", f"version={version}", "-D", f"release={version}"]
        inputs = scratch / "input"
        (inputs / "docs").mkdir(parents=True)
        chinese = edition_source(root, inputs / "docs/zh", "zh")
        templates = scratch / "gettext"
        subprocess.run([*sphinx, "-b", "gettext", chinese, templates], env=env, check=True)
        check_translations(source, root / "docs/locale/en/LC_MESSAGES", templates)
        for lang, edition in (("zh_CN", "zh"), ("en", "en")):
            content = chinese if edition == "zh" else edition_source(root, inputs / "docs/en", "en")
            subprocess.run([*sphinx, "-n", "-b", "html", "-D", f"language={lang}",
                            "-D", f"locale_dirs={root / 'docs/locale'}",
                            "-d", scratch / edition, content, site / edition], env=env, check=True)
        shutil.copyfile(root / "docs/landing.html", site / "index.html")
        check_site(site, xml)
        # Concurrent builds may render in parallel, then commit their three entries in order.
        directory_fd = os.open(output, os.O_RDONLY)
        try:
            fcntl.flock(directory_fd, fcntl.LOCK_EX)
            publish(site, output, scratch / "previous")
        finally:
            os.close(directory_fd)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=Path("build/docs"))
    parser.add_argument("--install-doxygen", type=Path, metavar="PATH",
                        help="download the pinned Linux tool into PATH before building")
    args = parser.parse_args()
    build(Path(__file__).resolve().parents[2], args.output.resolve(), args.install_doxygen)
