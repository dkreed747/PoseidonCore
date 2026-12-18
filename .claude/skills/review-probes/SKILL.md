---
name: review-probes
description: Probe a Poseidon Core PR by hand while reviewing it. Use when a review needs more than reading the diff: a Core served from a scratch site, a scratch plugin, a comparison with main, or a check on a check.
---

# Review probes

A review reads the diff, then tries to break the change. Reviews of this repository found most of
their bugs by running something the tests did not. `B` below is the build folder.

## Run it

| Want | How |
| --- | --- |
| Fly a mission in the sim | `POSEIDON_PLUGINS=$B/plugins POSEIDON_TREES=demo/trees $B/apps/poseidon-core/poseidon-core demo/mission.yaml track.csv demo/platform.yaml`. It ends in a second. Read `track.csv` and `track.csv.yaml` (the flown tree), not the picture |
| Serve a Core | Copy `$B/apps/poseidon-core/api` to a scratch site. In it: `POSEIDON_PLUGINS=$B/plugins POSEIDON_TREES=$PWD/trees ZENOH_CONFIG=core.json5 $B/apps/poseidon-core/poseidon-core platform.yaml > core.log &` |
| Drive it | `ZENOH_CONFIG=client.json5 POSEIDON_STATION=<scratch file> $B/apps/poseidon-cli/poseidon trees`. A second station is a second file |
| Add a node or Io of your own | One `.cpp` built with `g++ -std=c++23 -shared -fPIC -I libs/forge/include -I $B/libs/forge/include`, in its own subfolder of a plugin folder that also holds links to `$B/plugins/*` |
| Send a raw request | A small client on `libtriton_zenoh` that reads a request in protobuf text format and prints the reply. `tree/get` gives the revision an edit needs |
| The same file on main | `git worktree add /tmp/main origin/main`, build both, fly the same mission on each and `cmp` the tracks. A PR that claims no change in behavior gives the same bytes |

- Send a backgrounded Core's output to a file. A pipe hangs the shell.
- A mission with a far target and no `core: max_seconds` never ends: wrap a probe in `timeout`.
- To see an abort, start the Core as a direct child and read `wait $pid` (134). `kill -0` on an
  unreaped child lies.
- After a change of the Forge ABI, rebuild every scratch plugin: a stale one reads "unknown node
  type".

## What to try

| Area | Mistakes that found bugs |
| --- | --- |
| Mission and platform files | One mistake per file, written by a shell loop: a misspelt port, node type or type name, the old spelling of a changed type, a list for a struct, `010` and `0x10`, a `$key` inside a map, a second document, an alias bomb, nesting 100 deep, a file over 1 MB |
| Values and types | Limits of each kind (`Time` and `Duration` min and max, a 64-bit int in a 32-bit field), an enum whose zero is unlisted, a struct holding itself, an empty optional where a check runs, write then read back as text |
| Plugins | A node that blocks, throws or aborts in its constructor, in `on_start`, in `on_tick`, in `on_stop` and in its destructor. Two plugins that register one name. A manifest that disagrees with its class |
| Live edits | Two edits in a row on a composite that keeps state per child. One edit with thousands of operations. Eight clients editing at once. An edit while the fallback flies |
| The API | A request of 100 MB. A wildcard query. A retry of a request that already worked. A stop sent behind 40 unanswered edits, from the same session and from another |
| Restart | `kill -9` the Core mid-mission, restart it, read the state folder between steps, and hold a `poseidon watch` across the kill to see what a client sees |
| The CLI | Print with `tree`, feed each `port=value` back through `set`, and compare. A station file of garbage. `nan`, `inf`, a negative speed |
| A doc | Read each promise against the code path that keeps it. The throw path is where prose goes wrong |
| A new throw in the engine | Find who catches it on the API path and on the fallback path |

## A check on a check

A PR that adds a rule, a lint or a test suite is probed by breaking what it guards.

- For each rule, make one violation in a scratch copy and see the check fail with a message that
  names the fix. Then try what the rule's author did not: an untracked file, a renamed file, the
  other spelling GitHub or CMake accepts, an empty input.
- For a test suite, change the code under test one rule at a time and see the suite fail. A change
  that still passes is a rule with no test.
- A check that reads a list (checksums, allowed names) is tried with a line missing. Fail-open is
  the usual bug.
- Run the new check on the head of every other open PR.

## Report

Say what was run and what was not, in a review comment on the PR. A finding names the command
that shows it. A find outside the PR's scope becomes an issue, not a wider PR.
