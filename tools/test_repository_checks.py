#!/usr/bin/env python3
"""Exercise documentation checks and back-merge PR rendering entirely offline."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import textwrap
import unittest

from check_repository_docs import check_documents, check_readme_placement


ROOT = Path(__file__).resolve().parents[1]


class DocumentationTests(unittest.TestCase):
    def inspect(self, content, files=()):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory).resolve()
            document = root / "docs/README.md"
            document.parent.mkdir()
            document.write_text(content, encoding="utf-8")
            for name in files:
                target = root / name
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_text("fixture", encoding="utf-8")
            return check_documents(root, [document])

    def test_nested_encoded_reference_and_html_targets(self):
        checked, errors = self.inspect(
            '[notes](../notes(1).md#heading)\n'
            '[space](<../file name.md> "title")\n'
            '[encoded](../file%20name.md)\n'
            '[reference]: ../notes(1).md\n'
            '<img src="/images/photo.png" />\n',
            ["notes(1).md", "file name.md", "images/photo.png"],
        )
        self.assertEqual((5, []), (checked, errors))

    def test_examples_comments_external_links_and_fragments_are_ignored(self):
        checked, errors = self.inspect(
            '````markdown\n```\n[example](missing.md)\n````\n'
            '~~~\n<img src="missing.png">\n~~~\n'
            '    [indented](missing.md)\n'
            '`[inline](missing.md)`\n<!-- [comment](missing.md) -->\n'
            '[web](https://example.invalid/missing.md) [mail](mailto:test@example.invalid)\n'
            '[heading](#local-heading)\n'
        )
        self.assertEqual((0, []), (checked, errors))

    def test_missing_target_reports_original_file_and_line(self):
        checked, errors = self.inspect('```\nexample\n```\n[missing](gone.md)\n')
        self.assertEqual(1, checked)
        self.assertEqual(["docs/README.md:4: missing target: gone.md"], errors)

    def test_targets_outside_repository_are_rejected(self):
        checked, errors = self.inspect('[outside](../../outside.md)\n')
        self.assertEqual(1, checked)
        self.assertIn("outside the repository", errors[0])


class ReadmePlacementTests(unittest.TestCase):
    def test_hidden_readme_variants_cannot_replace_project_readme(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "README.md").write_text("# Project overview\n")
            (root / ".github").mkdir()
            for name in ("README.md", "readme.rst", "README"):
                with self.subTest(name=name):
                    hidden = root / ".github" / name
                    hidden.write_text("Workflow guide\n")
                    errors = check_readme_placement(root)
                    self.assertEqual(1, len(errors))
                    self.assertIn(str(Path(".github") / name), errors[0])
                    hidden.unlink()

    def test_descriptive_workflow_filename_preserves_project_readme(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "README.md").write_text("# Project overview\n")
            (root / ".github").mkdir()
            (root / ".github/WORKFLOWS.md").write_text("# Repository workflows\n")
            self.assertEqual([], check_readme_placement(root))

    def test_main_readme_must_exist_and_have_content(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            self.assertTrue(check_readme_placement(root))
            (root / "README.md").write_text(" \n")
            self.assertTrue(check_readme_placement(root))


FAKE_GH = '''\
import json
import os
from pathlib import Path
import shutil
import sys

args = sys.argv[1:]
root = Path(os.environ["RUNNER_TEMP"])
with (root / "calls.jsonl").open("a") as output:
    output.write(json.dumps(args) + "\\n")
if args[0] == "api":
    path = args[1]
    query = args[args.index("--jq") + 1]
    if path.endswith("/git/ref/heads/main"):
        print("a" * 40)
    elif path.endswith("/git/ref/heads/dev"):
        print("b" * 40)
    elif query == ".ahead_by":
        print(2)
    elif query == ".behind_by":
        print(1)
    elif path.endswith("...dev"):
        print("- Development-only commit")
    elif "/compare/dev..." in path:
        print("- Main fix one\\n- Main fix two")
    else:
        raise SystemExit("Unexpected API request: " + repr(args))
elif args[:2] == ["pr", "list"]:
    print(os.environ.get("EXISTING_PR", ""))
elif args[:2] in (["pr", "create"], ["pr", "edit"]):
    shutil.copyfile(args[args.index("--body-file") + 1], root / "captured-body.md")
    if args[1] == "create":
        print("https://github.com/owner/repo/pull/99")
else:
    raise SystemExit("Unexpected GitHub mutation: " + repr(args))
'''


class BackmergeTests(unittest.TestCase):
    def run_diverged(self, existing_pr):
        workflow = (ROOT / ".github/workflows/backmerge.yml").read_text()
        marker = "        run: |\n"
        self.assertEqual(1, workflow.count(marker), "Update the shell harness for the new workflow layout")
        script = textwrap.dedent(workflow.split(marker, 1)[1])
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            executable = root / "gh"
            executable.write_text(f"#!{sys.executable}\n" + FAKE_GH)
            executable.chmod(0o755)
            script_path = root / "backmerge.sh"
            script_path.write_text(script)
            env = dict(os.environ, PATH=str(root) + os.pathsep + os.defpath,
                       GH_TOKEN="offline-fixture", GH_REPO="owner/repo",
                       GITHUB_REPOSITORY="owner/repo", GITHUB_SERVER_URL="https://github.com",
                       GITHUB_STEP_SUMMARY=str(root / "summary.md"), RUNNER_TEMP=str(root),
                       EXISTING_PR=existing_pr)
            result = subprocess.run(["bash", str(script_path)], env=env, cwd=root,
                                    capture_output=True, text=True, timeout=15)
            self.assertEqual(0, result.returncode, result.stdout + result.stderr)
            body = (root / "captured-body.md").read_text()
            self.assertIn("- Main fix one\n- Main fix two", body)
            self.assertIn("- Development-only commit", body)
            self.assertNotIn("gh api", body)
            calls = [json.loads(line) for line in (root / "calls.jsonl").read_text().splitlines()]
            changes = [call for call in calls if call[:2] in (["pr", "create"], ["pr", "edit"])]
            self.assertEqual(1, len(changes))
            self.assertEqual("edit" if existing_pr else "create", changes[0][1])

    def test_new_pull_request_contains_both_commit_lists(self):
        self.run_diverged("")

    def test_existing_pull_request_is_updated_without_duplication(self):
        self.run_diverged("99")


if __name__ == "__main__":
    unittest.main(verbosity=2)
