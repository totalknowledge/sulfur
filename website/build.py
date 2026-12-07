#!/usr/bin/env python3
"""Build the static website, header reference and checked navigation."""
import argparse
from collections import defaultdict
import html
from html.parser import HTMLParser
import json
import os
from pathlib import Path
import re
import shutil
from urllib.error import HTTPError
from urllib.parse import quote, unquote, urlsplit
from urllib.request import Request, urlopen

import markdown
from pygments import highlight
from pygments.formatters import HtmlFormatter
from pygments.lexers import CLexer


SITE = Path(__file__).resolve().parent
ROOT = SITE.parent
REPO = "totalknowledge/sulfur"
GITHUB = f"https://github.com/{REPO}"
SDK_ARCHIVE = "sulfur-linux-x86_64.tar.gz"
PAGES = {
    "about": "About",
    "capabilities": "Capabilities",
    "getting-started": "Get started",
    "reference": "API",
    "examples": "Examples",
    "benchmarks": "Benchmarks",
    "architecture": "Architecture",
    "projects": "Projects",
    "downloads": "Downloads",
    "contributing": "Contributing",
}
PRIMARY = ("capabilities", "getting-started", "reference", "examples", "downloads")
API_INDEX = "api/index.html"
GUIDES = {p.stem for p in (SITE / "guides").glob("*.md")}
CATEGORIES = {
    "resources": ("Assets and formats", ("format.h", "format/asset.h", "format/image.h", "format/svg.h",
        "format/model.h", "format/obj.h", "format/fbx.h", "format/gltf.h",
        "format/x3d.h", "format/x3d_static_scene.h", "format/scene.h", "format/mesh.h")),
    "math": ("Math, geometry and physics", ("math.h", "math/", "physics.h")),
    "execution": ("Device, Memory, Compute and Scheduler",
        ("compute.h", "memory.h", "scheduler.h", "scheduler_native.h", "device.h")),
    "scene": ("Scene, Mesh and Animation", ("format/scene_document.h", "scene.h", "mesh.h", "animation.h", "appearance.h",
        "scene_physics.h")),
    "graphics": ("Graphics, visuals and text",
        ("graphics.h", "graphics_mesh.h", "graphics_scene.h", "graphics_svg.h", "graphics_video.h", "text.h")),
    "desktop": ("Panes, windows and UI", ("window.h", "ui.h", "ui/")),
    "audio": ("Audio and spatial sound", ("format/audio.h", "audio.h", "audio/", "scene_audio.h",
        "scene_acoustics.h", "format/audio/")),
    "video": ("Video and recording", ("video_playback.h", "video.h", "video_vulkan.h",
        "format/video/", "format/webm.h")),
    "embed": ("Embed and isolated workers", ("embed.h", "embed/", "execution_policy.h", "sandbox.h")),
    "network": ("Networking and WebTransport", ("network.h", "webtransport.h", "cache.h")),
    "core": ("Core, Event and Runtime", ("event.h", "runtime.h", "input.h", "clipboard.h", "status.h", "version.h")),
}


def version():
    text = (ROOT / "MODULE.bazel").read_text()
    return re.search(r'\bversion\s*=\s*"([0-9]+\.[0-9]{2}\.[0-9]{4})"', text).group(1)


def latest_assets(discover):
    if not discover:
        return None
    headers = {"Accept": "application/vnd.github+json", "User-Agent": "Sulfur website build"}
    if token := os.environ.get("GH_TOKEN"):
        headers["Authorization"] = f"Bearer {token}"
    request = Request(f"https://api.github.com/repos/{REPO}/releases/latest", headers=headers)
    try:
        with urlopen(request, timeout=20) as response:
            release = json.load(response)
    except HTTPError as error:
        if error.code == 404:
            return None
        raise

    tag = release["tag_name"]
    if not re.fullmatch(r"v[0-9]+\.[0-9]{2}\.[0-9]{4}", tag):
        raise ValueError(f"Unexpected SDK release tag {tag}")
    asset_names = {asset["name"] for asset in release["assets"]}
    archive = SDK_ARCHIVE
    if not asset_names.intersection((archive, f"{archive}.sha256")):
        archive = f"sulfur-{tag[1:]}-linux-x86_64.tar.gz"
    expected = (archive, f"{archive}.sha256")
    matches = {asset["name"]: asset for asset in release["assets"] if asset["name"] in expected}
    if not matches:
        return None
    for name in expected:
        asset = matches.get(name, {})
        url = f"{GITHUB}/releases/download/{tag}/{name}"
        if asset.get("browser_download_url") != url or asset.get("state") != "uploaded" or asset.get("size", 0) < 1:
            raise ValueError(f"GitHub release {tag} has a missing or invalid {name} asset")
    return tag, expected, matches


PUBLIC_DECLARATION = re.compile(
    r"^#[ \t]*define[ \t]+((?:SULFUR_|sulfur_)\w+)"
    r"|^\w[^\n;{}]*?\b(sulfur_\w+)[ \t]*(?=\()"
    r"|^(?:typedef |extern |})[^;\n]*?\b(sulfur_\w+)[ \t]*(?=;)"
    r"|^typedef [^\n;]*?\([ \t]*\*[ \t]*(sulfur_\w+)[ \t]*\)"
    r"|^[ \t]+(SULFUR_\w+)[ \t]*(?=[=,]|$)",
    re.MULTILINE,
)


def api_reference(output):
    header_root = ROOT / "include" / "sulfur"
    (output / "api").mkdir(exist_ok=True)
    groups = defaultdict(list)
    symbols = {}
    for source in sorted(header_root.rglob("*.h")):
        relative = source.relative_to(header_root)
        name = relative.as_posix()
        group, = [key for key, (_, patterns) in CATEGORIES.items()
                  if any(name == pattern or pattern.endswith("/") and name.startswith(pattern)
                         for pattern in patterns)]
        url = f"{name}.html"
        groups[group].append(f'<li><a href="{url}"><code>&lt;sulfur/{name}&gt;</code></a></li>')
        target = output / "api" / url
        target.parent.mkdir(parents=True, exist_ok=True)
        header = source.read_text()
        guard = re.match(r"\s*#ifndef[ \t]+(\w+)", header)
        for match in PUBLIC_DECLARATION.finditer(header):
            symbol = next(value for value in match.groups() if value is not None)
            if guard and symbol == guard[1]:
                continue
            line = header.count("\n", 0, match.start()) + 1
            symbols.setdefault(symbol, f"api/{url}#line-{line}")

        code = highlight(header, CLexer(stripnl=False), HtmlFormatter(cssclass="codehilite", lineanchors="line"))
        body = (f'<h1 class="api-header">&lt;sulfur/{name}&gt;</h1>'
                f'<p><a href="{("../" * (len(relative.parts) - 1))}index.html#{group}">Public C API</a></p>'
                f'{code}')
        target.write_text(shell("reference", f"<sulfur/{name}>", body, article=True,
                                root="../" * len(relative.parts)))

    topics = "".join(f'<li><a href="#{key}">{title}</a></li>' for key, (title, _) in CATEGORIES.items())
    sections = "".join(f'<section><h2 id="{key}">{title}</h2><ul>{"".join(groups[key])}</ul></section>'
                       for key, (title, _) in CATEGORIES.items())
    body = ('<h1>Public C API</h1><p><a href="symbols.html">Symbol index</a> · '
            '<a href="../reference.html">Usage guide</a></p>'
            f'<ul>{topics}</ul>{sections}')
    (output / API_INDEX).write_text(shell("reference", "Public C API", body, article=True, root="../"))
    entries = "".join(f'<li><a href="../{url}"><code>{symbol}</code></a></li>'
                      for symbol, url in sorted(symbols.items(), key=lambda pair: pair[0].casefold()))
    body = f'<h1>Symbol index</h1><p><a href="index.html">Browse by capability</a></p><ul>{entries}</ul>'
    (output / "api" / "symbols.html").write_text(shell("reference", "Symbol index", body, article=True, root="../"))
    return symbols


def rewrite_markdown_links(text):
    def move(match):
        url = match.group(1)
        parts = urlsplit(url)
        if parts.scheme or parts.netloc or not parts.path:
            return match.group(0)
        path = re.sub(r"^(?:\.\./)+", "", parts.path).removeprefix("docs/")
        stem = Path(path).stem
        fragment = f"#{parts.fragment}" if parts.fragment else ""
        if path == "README.md":
            return f"](technical-reference.html{fragment})"
        if path.endswith(".md") and stem in GUIDES:
            return f"]({stem}.html{fragment})"
        if path.startswith(("examples/", "include/", "benchmarks/", "src/", "tests/", "tools/", "scripts/")) or path in (
            "MODULE.bazel", "LICENSE", "BUILD.bazel", ".bazelrc"
        ):
            return f"]({GITHUB}/blob/main/{path}{fragment})"
        return match.group(0)
    return re.sub(r"\]\(([^ )]+)\)", move, text)


def render_markdown(text):
    converter = markdown.Markdown(extensions=["fenced_code", "tables", "toc", "codehilite"],
                                  extension_configs={"codehilite": {"guess_lang": False}})
    body = converter.convert(rewrite_markdown_links(text))
    return body, converter.toc


def shell(key, title, body, *, article=False, toc="", root=""):
    urls = {page: root + (API_INDEX if page == "reference" else f"{page}.html") for page in PAGES}
    navigation = "".join(f'<a href="{urls[page]}"{aria(page == key)}>{PAGES[page]}</a>' for page in PRIMARY)
    footer = "".join(f'<a href="{urls[page]}">{label}</a>' for page, label in PAGES.items())
    content = f'<main id="content" class="layout{ " with-toc" if toc else ""}">' if article else '<main id="content">'
    if toc:
        content += f'<aside aria-label="On this page">{toc}</aside>'
    content += f'<article class="prose">{body}</article>' if article else body
    return f'''<!doctype html>
<html lang="en"><head>
<meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<meta name="description" content="Sulfur is a compute-first C23 development foundation for native applications.">
<title>{html.escape(title)} · Sulfur</title>
<link rel="icon" href="{root}assets/sulfur.png"><link rel="stylesheet" href="{root}assets/site.css">
</head><body>
<a class="skip" href="#content">Skip to content</a>
<header class="masthead"><div class="wrap top">
<a class="wordmark" href="{root}index.html"><img src="{root}assets/sulfur.png" alt="" width="35" height="35">Sulfur</a>
<nav aria-label="Main navigation">{navigation}</nav>
<a class="source-link" href="{GITHUB}">GitHub <span aria-hidden="true">↗</span></a>
</div></header>
{content}</main>
<footer><div class="wrap footer-grid"><div><a class="wordmark" href="{root}index.html">Sulfur</a>
<p>C23 · Open source under the MIT license</p></div>
<nav aria-label="Site directory">{footer}</nav></div></footer>
</body></html>'''


def aria(current):
    return ' aria-current="page"' if current else ""


def downloads(assets):
    if assets is None:
        return f'<p><a class="button primary" href="{GITHUB}/releases">View GitHub Releases ↗</a></p>'
    tag, names, matches = assets
    archive, checksum = (html.escape(matches[name]["browser_download_url"], quote=True) for name in names)
    return (f'<p class="actions"><a class="button primary" href="{archive}">Download SDK {tag[1:]}</a>'
            f'<a class="button" href="{checksum}">SHA-256</a>'
            f'<a href="{GITHUB}/releases/tag/{tag}">Release notes</a></p>')


class Links(HTMLParser):
    def __init__(self, source):
        super().__init__(convert_charrefs=True)
        self.ids = set()
        self.urls = set()
        self.feed(source)

    def handle_starttag(self, tag, attrs):
        for name, value in attrs:
            if name == "id" or tag == "a" and name == "name":
                self.ids.add(value)
            if name in ("href", "src") and value:
                self.urls.add(value)


def validate(output):
    pages = {path: Links(path.read_text()) for path in output.rglob("*.html")}
    problems = []
    for path, parsed in pages.items():
        for url in parsed.urls:
            parts = urlsplit(url)
            if parts.scheme or parts.netloc:
                continue
            url_path = unquote(parts.path)
            target = (path.parent / url_path).resolve() if url_path else path
            if target.is_dir():
                target /= "index.html"
            if (url_path.startswith("/") or not target.is_relative_to(output) or not target.is_file()
                or parts.fragment and target in pages and unquote(parts.fragment) not in pages[target].ids):
                problems.append(f"{path.relative_to(output)}: {url}")
    if problems:
        raise ValueError("Broken site links:\n" + "\n".join(sorted(problems)))
    print(f"Validated internal links and anchors across {len(pages)} HTML pages.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=ROOT / "build-website")
    parser.add_argument("--discover-release", action="store_true")
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    shutil.copytree(SITE / "assets", output / "assets", dirs_exist_ok=True)
    with (output / "assets" / "site.css").open("a") as styles:
        styles.write(HtmlFormatter(style="github-dark").get_style_defs(".codehilite"))
    symbols = api_reference(output)
    assets = latest_assets(args.discover_release)
    sdk_version = assets[0][1:] if assets else version()
    sdk_archive = assets[1][0] if assets else SDK_ARCHIVE
    home = (SITE / "home.html").read_text().replace("{{version}}", version())
    (output / "index.html").write_text(shell("home", "Compute-first development", home))
    for key, title in (PAGES | {guide: guide.replace("-", " ").capitalize() for guide in sorted(GUIDES)}).items():
        source = SITE / (f"guides/{key}.md" if key in GUIDES else f"{key}.md")
        text = source.read_text().replace("{{version}}", version())
        text = text.replace("{{sdk_version}}", sdk_version).replace("{{sdk_archive}}", sdk_archive)
        text = re.sub(r"\{\{api:(\w+)\}\}", lambda match: symbols[match[1]], text)
        body, toc = render_markdown(text)
        body = body.replace("<p>{{downloads}}</p>", downloads(assets))
        (output / f"{key}.html").write_text(shell(key, title, body, article=True,
                                                   toc=toc if text.count("\n## ") > 3 else ""))
    validate(output)


if __name__ == "__main__":
    main()
