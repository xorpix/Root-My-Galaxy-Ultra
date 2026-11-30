#!/usr/bin/env python3
"""Check local Markdown/HTML link targets without network or build dependencies.

Checks inline links, reference definitions, HTML src/href attributes and the
root README's placement. URL availability and heading fragments are outside
this file check.
"""
from html import unescape
from html.parser import HTMLParser
from pathlib import Path
import re
import subprocess
import sys
from urllib.parse import unquote, urlsplit


INLINE_LINK = re.compile(
    r"!?\[[^\]\n]*\]\([ \t]*(<[^>\n]+>|(?:\\.|[^()\s]|\([^()\n]*\))+)"
    r"(?:[ \t]+(?:\"[^\"\n]*\"|'[^'\n]*'|\([^()\n]*\)))?[ \t]*\)"
)
REFERENCE = re.compile(r"^[ \t]{0,3}\[[^\]\n]+\]:[ \t]*(<[^>\n]+>|\S+)", re.M)


def prose(text):
    """Keep line numbers while excluding comments and fenced/indented examples."""
    text = re.sub(r"<!--.*?-->", lambda m: "\n" * m[0].count("\n"), text, flags=re.S)
    result = []
    fence = None
    for line in text.splitlines(keepends=True):
        marker = re.match(r"^[ ]{0,3}(`{3,}|~{3,})", line)
        if fence:
            if re.fullmatch(r"[ ]{0,3}" + re.escape(fence[0]) +
                            r"{" + str(fence[1]) + r",}[ \t]*", line.rstrip("\r\n")):
                fence = None
            result.append("\n" if line.endswith("\n") else "")
        elif marker:
            fence = (marker[1][0], len(marker[1]))
            result.append("\n" if line.endswith("\n") else "")
        elif line.startswith(("    ", "\t")):
            result.append("\n" if line.endswith("\n") else "")
        else:
            result.append(re.sub(r"(`+).*?\1", "", line))
    return "".join(result)


class HtmlLinks(HTMLParser):
    def __init__(self):
        super().__init__()
        self.links = []

    def handle_starttag(self, tag, attrs):
        for name, value in attrs:
            if name in {"src", "href"} and value:
                self.links.append((self.getpos()[0], value))


def destinations(text):
    text = prose(text)
    for pattern in (INLINE_LINK, REFERENCE):
        for match in pattern.finditer(text):
            yield text.count("\n", 0, match.start()) + 1, match[1].strip("<>")
    parser = HtmlLinks()
    parser.feed(text)
    yield from parser.links


def check_documents(root, documents):
    root = root.resolve()
    checked = 0
    errors = []
    for document in documents:
        for line, destination in destinations(document.read_text(encoding="utf-8")):
            url = urlsplit(unescape(destination))
            if url.scheme or url.netloc or not url.path:
                continue
            checked += 1
            path = unquote(re.sub(r"\\([() ])", r"\1", url.path))
            base = root if path.startswith("/") else document.parent
            target = (base / path.lstrip("/")).resolve()
            location = f"{document.relative_to(root)}:{line}"
            if not target.is_relative_to(root):
                errors.append(f"{location}: target is outside the repository: {destination}")
            elif not target.exists():
                errors.append(f"{location}: missing target: {destination}")
    return checked, errors


def check_readme_placement(root):
    """A .github README takes precedence over the main project README on GitHub."""
    errors = []
    readme = root / "README.md"
    if not readme.is_file() or not readme.read_text(encoding="utf-8").strip():
        errors.append("README.md: main project README is missing or empty")
    github = root / ".github"
    if github.is_dir():
        for path in sorted(github.iterdir()):
            if path.is_file() and path.name.split(".", 1)[0].casefold() == "readme":
                errors.append(f"{path.relative_to(root)}: overrides the main project README on GitHub; "
                              "use a descriptive guide filename")
    return errors


def main():
    root = Path(__file__).resolve().parents[1]
    result = subprocess.run(
        ["git", "ls-files", "--cached", "--others", "--exclude-standard", "-z", "--", "*.md"],
        cwd=root, check=True, capture_output=True,
    )
    documents = sorted({root / name.decode("utf-8") for name in result.stdout.split(b"\0")
                        if name and (root / name.decode("utf-8")).is_file()})
    checked, errors = check_documents(root, documents)
    errors.extend(check_readme_placement(root))
    for error in errors:
        print(error, file=sys.stderr)
    print(f"Checked {checked} local links in {len(documents)} Markdown files; {len(errors)} errors.")
    return bool(errors)


if __name__ == "__main__":
    sys.exit(main())
