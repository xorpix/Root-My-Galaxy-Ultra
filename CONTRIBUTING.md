# Contributing

Use the [bug report form](https://github.com/xorpix/Root-My-Galaxy-Ultra/issues/new?template=bug_report.yml).
Include the phone model, chipset if known, firmware and app build. A CI build
can have the same version as a stable release, so include its run number or
link. Remove personal information and tokens from public attachments.

See the [documentation index](docs/README.md) for guides and the
[device support record](docs/S26-ULTRA-SUPPORT.md) for validation history.

## Changes and review

Keep each change focused on one problem. A pull request should explain the
resulting behavior, the checks actually run, and any remaining validation.
Distinguish host tests, build checks and device testing; record the device and
revision when claiming a device result.

`main` is the release branch. It can include changes awaiting publication.
Use the [published tag](https://github.com/xorpix/Root-My-Galaxy-Ultra/releases/latest)
to identify the stable source. `dev` is the integration branch.

The [back-merge workflow](.github/workflows/backmerge.yml) can fast-forward
`dev` when it has no independent changes. If the branches diverge, the
workflow needs permission to open a pull request. Review both histories
before merging.

## Repository checks

These checks use Python's standard library, Git and Bash. They run offline and
do not need an Android SDK or signing credentials:

```sh
python3 tools/check_repository_docs.py
python3 tools/test_repository_checks.py
git diff --check
```

The documentation check validates local file and directory destinations in
Markdown links and HTML image/link attributes. External URLs and heading
fragments are outside its scope. It also prevents a README under `.github/`
from replacing the main project README on the repository homepage. The tests
exercise those checks and render back-merge descriptions using an isolated
fake GitHub CLI.

Run the existing checks appropriate to any application, native, translation or
backend changes as well. The [workflow guide](.github/WORKFLOWS.md) identifies each
workflow's role. Documentation checks do not establish application correctness.

## Files and records

| Location | Role |
|---|---|
| [app/](app/) | Android application, resources and bundled assets |
| [d2helper/](d2helper/) and [d2-shared/](d2-shared/) | Companion application and shared code |
| [native/](native/) | Native integration sources and notices |
| [backends/](backends/) | Current bundled-component manifests and corresponding source records |
| [tools/](tools/) | Repository tooling and host checks |
| [docs/](docs/) | Guides, release notes and dated validation records |

Keep manifests, source records and their matching artifacts together. Hash-pinned
patches and provenance archives are retained inputs, not disposable build output.
Avoid formatting them as part of unrelated cleanup.

Keep dated reports as records of the revisions they describe. Put current
instructions in the relevant guide and link to historical evidence when needed;
an old successful test does not validate a later revision.

Local SDK paths, environment files and signing material belong outside commits.
An `.env.example` may contain placeholder values. Existing release keys remain
private; repository cleanup does not rotate signing identities.
