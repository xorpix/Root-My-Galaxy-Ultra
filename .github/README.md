# Repository workflows

This index describes the active workflows. The linked YAML files define the
exact event filters, permissions and job conditions.

## Maintenance and releases

| Workflow | Responsibility |
|---|---|
| [Repository checks](workflows/repository-checks.yml) | Local documentation targets and offline back-merge regression tests on relevant pushes and pull requests |
| [Back-merge](workflows/backmerge.yml) | Bring `main` into `dev` after a `main` push or manual request; divergent branches receive a pull request |
| [CI Build](workflows/ci.yml) | Integration builds and prereleases for `dev`, with a manual dispatch option |
| [Release Build](workflows/release.yml) | Stable release builds; automatic publication is restricted to qualifying release-note commits, with a manual dispatch option |
| [Daily backend compatibility](workflows/backend-compatibility.yml) | Source and compatibility checks with a bot-owned alert for failures |
| [Weekly backend release](workflows/backend-refresh.yml) | Scheduled backend build and release process; see its [reference guide](../tools/backend-refresh/README.md) |
| [Translation checks](workflows/translations.yml) | Resource consistency checks on relevant pushes and pull requests |

## Qualification

| Workflow | Responsibility |
|---|---|
| [Early Root Test Build](workflows/early-root-test.yml) | Existing application-path validation for relevant repository pull requests and manual testing |
| [SusFS native qualification](workflows/susfs-native.yml) | Native source and bundled-artifact qualification on relevant pull requests |
| [SusFS repair qualification](workflows/susfs-repairs.yml) | Repair-source qualification on relevant pull requests |
| [SusFS upstream patch checks](workflows/susfs-upstream-patches.yml) | Retained upstream patch checks on relevant pull requests |

The Early Root workflow still has active pull-request checks and is retained.
The retired 1.2.14 candidate and issue #68 round-3 builders remain in Git history;
their tests and historical run records are preserved. The `issue68-test-apk`
branch is also retained because issue comments can link to its files.

Repository checks use read-only permissions and no signing credentials. Their
success validates repository maintenance, not an Android build or a device run.
