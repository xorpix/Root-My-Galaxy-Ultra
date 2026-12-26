# Repository workflows

This guide describes the active workflows. The linked YAML files define the
exact event filters, permissions and job conditions.

## Maintenance and releases

| Workflow | Responsibility |
|---|---|
| [Repository checks](workflows/repository-checks.yml) | Local documentation targets and offline back-merge regression tests on relevant pushes and pull requests |
| [Back-merge](workflows/backmerge.yml) | Sync `dev` after a `main` push or manual request. Opening a PR for diverged branches requires `can_approve_pull_request_reviews` in the repository Actions settings. |
| [CI Build](workflows/ci.yml) | Publish prereleases on `dev` pushes or from the branch selected for a manual run. CI builds can share a stable version number. |
| [Release Build](workflows/release.yml) | Publish on qualifying release-note commits or by manual request. Adding draft notes alone does not publish a release. |
| [Daily backend compatibility](workflows/backend-compatibility.yml) | Check compatibility daily at 02:43 UTC and report failures without publishing a release. |
| [Weekly backend release](workflows/backend-refresh.yml) | Check for changes on Mondays at 03:17 UTC. See the [schedule and exceptions](../tools/backend-refresh/README.md). |
| [Translation checks](workflows/translations.yml) | Check translations, compile Android resources and run app unit tests on relevant pushes and pull requests. |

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

Workflows that create pull requests also require **Settings > Actions > General
> Allow GitHub Actions to create and approve pull requests**
(`can_approve_pull_request_reviews = true`). This is a repository setting and is
separate from a job's `pull-requests: write` permission. It is enabled for this
repository; without it, `createPullRequest` fails with a GraphQL permission
error.
