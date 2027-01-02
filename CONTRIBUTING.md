# Contributing

Planning lives in GitHub: milestones are the roadmap, issues are the work, a PR closes one issue.

```mermaid
flowchart LR
  i["Issue<br/>milestone + labels"] --> b["Branch<br/>from main, for that issue"] --> pr["PR<br/>Closes #N"]
  pr --> rev["Independent reviews<br/>3 kickbacks each"]
  rev -->|"fine-to-merge, checks green"| m["Merge, issue closes"]
  rev -->|"needs-human-approval"| d["Devon decides"] --> m
  rev -->|"a 4th kickback"| d
```

## Issue

- No branch without an issue. Found something mid-PR that is out of scope: open an issue, do not
  widen the PR.
- Every issue has one milestone, or none if it is backlog, and one kind label.

| Label | Means |
| --- | --- |
| `build-order` | A numbered PR of the Build order in `docs/architecture.md` |
| `deferred` | Decided and designed, left out on purpose. The issue says what it waits for |
| `follow-up` | Found by a review or a probe, not yet fixed |
| `bug`, `enhancement`, `documentation` | From using the system |

## Branch and PR

- One issue, one branch, one PR. Name the branch `<issue>-<short-name>`. An agent's branch name is
  assigned to it, so the line that counts is `Closes #<issue>` in the PR body.
- The PR takes the issue's milestone. Rules for the change itself are in `CLAUDE.md`.
- The `PR rules` check (`.github/pr_rules.sh`) holds every PR to four things: under 1000
  changed lines unless Devon adds the label `size-approved`, `Closes #N` in the body, written just
  so, one merge label, and `needs-human-approval` when it touches a contract's files
  (the list is in the script) or the rules (`.github/`, `cmake/rules.cmake`).
- On a PR, clang-tidy reads what the PR reaches, and a PR of only docs builds nothing. Main checks
  everything after a merge, so a PR can be green and main red.
- A deferred item built inside a larger PR is closed by that PR: `Closes #12, closes #31`.
- A PR that breaks a mission file, a plugin or a client says so in `CHANGELOG.md`, with what to do about it.
- A PR keeps no log. What it leaves behind has three places:

| What | Where |
| --- | --- |
| A decision, its reason, and what was tried and did not work | An ADR in `docs/decisions/`: a row in the one for its subject, or a new one |
| A default taken for Devon to confirm | A row in `docs/decisions/defaults.md` |
| Something left out, or a pain point | An issue, `deferred` or `follow-up` |

## Review

Each PR gets fresh reviewers that see the code and the issue, not the implementer's conclusions.

| Reviewer | Asks | When |
| --- | --- | --- |
| Security | Can this be misused or made to fail unsafe? | When the classification calls for it |
| Usability | Is it obvious to whoever uses it: a plugin author, an API client, another agent? | Always |
| Quality | Is it clean, by the rules in `CLAUDE.md`, a deeper fix instead of another patch, and easier to navigate after the merge? | Always |
| Correctness | Is the issue really done, sensibly, with tests or reproducible criteria that prove it? | Always |

- A reviewer sends work back at most 3 times. A fourth goes to Devon.
- Only a reviewer merges, never the implementer.
- Merge only when main's newest finished run is green, or when the PR fixes it. This shows it, and
  only `success` counts:

  ```sh
  gh api 'repos/dkreed747/poseidoncore/actions/workflows/ci.yml/runs?branch=main&event=push' \
    --jq 'first(.workflow_runs[] | select(.run_attempt > 1 or
      (.status == "completed" and .conclusion != "cancelled"))) | .conclusion // .status, .html_url'
  ```

  If a red run is not the code's fault, run its failed jobs again.
- What a person can write works, is refused, or is named once at the start. A sentence in the docs
  that it has no effect is none of the three.

## Classification

| Label | When | Merge |
| --- | --- | --- |
| `needs-human-approval` | The PR changes a contract (Forge ABI, Triton wire, YAML format), a safety default or a call Devon made, or a reviewer finds it goes against the architecture docs | Devon, given the reason, the impact, open questions and where to look |
| `fine-to-merge` | Everything else | A reviewer, once every review passes and every check is green |

## Release

A release can be made of any commit of main whose checks are green. Nothing starts by itself. The maintainer
says yes before step 1 merges, as a public image cannot be taken back.

1. A PR sets `VERSION`, and with it `demo/client/flight.txt`. It gives the changelog's section its date, and takes the
   record of the API again: `<build>/libs/triton/api_now.txt` becomes `libs/triton/tests/api_record.txt`.
   `VERSION` changes in no other PR, because the guides pull the images of the version it names.
2. Tag that merge as `v<VERSION>`, and push the tag. A tag cannot move: a mistake is a new version.
3. Actions, "Release images", Run workflow, from the tag. The maintainer approves the run. It tests and
   publishes `poseidon-core` and `poseidon-workbench`. A run that stopped halfway can run again.
4. Look at both packages: they must be public. One that is private is made public by the maintainer, in its
   Package settings, Danger Zone, Change visibility. Then follow the plugin guide with them, from a new clone.
5. Actions, "Publish docs", Run workflow, on main. It publishes main and not the tag, so no other PR merges
   between step 1 and this one.
6. A GitHub release from the tag, with the changelog's section as its text.
