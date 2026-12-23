# ADR 0010: A mission file is a `TreeDef`, and a subtree is expanded before the compiler

Dec 15, 2026 · @Devon Reed · status: built. Agents made these calls while prototyping and Devon has not reviewed them, but for those marked **D**, which are his

```mermaid
flowchart LR
  files["Library: .yaml files"] -->|"from_yaml"| lib["Library: TreeDef by name"]
  mission["Mission text"] -->|"from_yaml"| def["TreeDef"]
  def --> expand
  lib --> expand
  expand -->|"one plain TreeDef"| compile --> engine["Engine"]
```

## The file

| # | Decision | Why |
| --- | --- | --- |
| 1 | `from_yaml(text)` and `to_yaml(def)` work on strings | The same two calls serve a file, a database row and an API upload |
| 2 | `libs/core_yaml` is the only user of yaml-cpp | The engine stays free of third-party code |
| 3 | The file is `TreeDef` and nothing more: `poseidon`, `tree`, `role` (ADR 0021), `fallback` (ADR 0014, row 2a), `interface`, `blackboard`, `root`. A node is `type`, `id`, `ports`, `children` | One shape to learn, and the compiler is the only judge of meaning |
| 4 | A port value is a literal, `$key`, or `~` for unbound. `$$` starts a literal `$` | `~` lets a tree discard an output whose default is a key |
| 5 | A plain scalar is the first of bool, int, float, string that reads it. Quoted is a string. Only `true` and `false` are bools | YAML 1.2, so `on`, `yes` and `no` stay strings |
| 6 | A whole number is decimal: `010` is ten and `0x10` is no number | yaml-cpp read `[010, 020, 5]` as (8, 16, 5) |
| 7 | The reader knows no types. A map is a struct's fields, a list a list, and the port's type reads them at compile, through `coerce` | One place where a value meets a type, so a file, a default and the wire are refused in the same words |
| 8 | A type is named as the catalog prints it: `optional<T>`, `list<T>`, `namespace.Name` | One spelling to learn |
| 9 | An id, a time and a duration are written as text and read by the port's type | A reader without types cannot tell `90s` from a string, and need not |
| 10 | `~` inside a list or a map is nothing, for an optional. A `$key` there is refused | A key binds a whole port (#118) |
| 11 | A field the reader does not know, or a repeated one, is an error | `port:` for `ports:` would drop the bindings in silence. yaml-cpp kept the first or the last, depending on the call |
| 12 | The writer quotes every string and gives every float a `.` or an exponent. The round-trip tests compare definitions with `==` | A literal comes back with the type it left with |
| 13 | A reader error names the line and the node's type | The node may have no ID yet, and the line is where to look |
| 14 | A file is one document, at most 1 MiB, 10 000 nodes and 100 levels, counted through aliases. A value over 100 deep or a type name over 16 wrappers is refused. Expansion has the same node and depth caps | A 600 byte file of nested aliases is refused in milliseconds, and a file cannot run the stack out |

## Subtrees and the library

| # | Decision | Why |
| --- | --- | --- |
| 15 | `expand(mission, library, registry)` puts the nodes of each subtree below the node that uses it, before `compile`. That node runs its one child and ends as it does (#163) | A person sees the subtree by its name, with a status. Every binding is checked again against the real nodes |
| 16 | A subtree's interface is a list of Forge `Port`s on `TreeDef` | A subtree binds and lists like a node |
| 17 | Each use gets its own copy of the subtree's keys, named `LoiterFor#8.leg` after the path of the use. A mission cannot write a `#` in a key | One private scope in the blackboard. Two uses cannot see each other, nor the mission either |
| 18 | Inside a subtree a `$name` is a port, one of its keys or a world key | A subtree must not reach the keys of the mission that uses it |
| 19 | An interface default is a literal, inputs only. `expand` holds a use's bindings to its interface ports, and `compile` a node's to its own, both through `fit_binding` | A world key is reached by leaving the inner port unbound. The error names the use, not a node inside, but for row 19a. One rule, so the two cannot disagree |
| 19a | A subtree may pass an optional input to a port that needs a value. It is saved, and a use that leaves the input out is refused, by an error that names the node inside | One subtree serves nodes that need the value and nodes that have none, such as a behavior's depth on two kinds of vehicle |
| 19b | When a use leaves out an optional input, the port it is passed to is left out too, so that port's own default counts. `~` in the use still means nothing, and so does an output the input is passed to | The port is not required, and a writer expects its default. An output whose default is a key would write to it unasked |
| 19c | An output that a use leaves out, and that a node of the subtree reads, is a private key of that use | The nodes of a subtree pass it on to each other, whether the mission wants it or not. One that no node reads makes no key, so such a subtree can still be inserted in flight |
| 19d | A name of an input, an output or a private key is 1 to 64 letters, digits, `_`, `-` and `.` | Lists, refusals and logs print it as it is. A line break in it forged a line of `poseidon nodes` (#400) |
| 20 | No `requires` list | The compiler already rejects a tree whose nodes need a key nothing provides |
| 21 | `Library` is a map of name to `TreeDef`. The hand-written files come from `$POSEIDON_TREES`, else `/var/lib/poseidon/trees`, and what is saved from the store (ADR 0005, rows 11 to 21) | Format, storage and expansion do not know each other. A database is another `Store` (#57) |
| 22 | A library entry that cannot be read or is no tree is reported, and a start of its name says why (ADR 0005, row 17). One with a node type's name is left out. Of two files with one tree's name the first by file name is used, and the report names both. A `$POSEIDON_TREES` that is no directory stops the Core | One bad file must not stop boot. A wrong path is a mistake to fix on the bench |
| 23 | The headless Core writes the trees as flown beside the track (`track.csv.yaml`), with a path as each node's `id`. The track names a node by the same path. The reader refuses the file | One name for a node in the track, the file and an error. The mission's own file flies again |

## Small calls, confirmed by Devon on Dec 22, 2026

**D**, each one.

| # | Question | Decision | Instead of |
| --- | --- | --- | --- |
| S1 | A string that reads as a number | Quoted, as in a file: `label='"5"'`. The refusal says so | Guess from the port's type |
| S2 | `nan` and `inf` | `.nan` and `.inf`, as YAML has them. `nan` is a string | Read both spellings |
| S3 | Duration text | A whole count and a unit: `90s`, `1500ms`, `2h`. Units ns, us, ms, s, min, h. No `1.5s` | Decimals, or ISO 8601 `PT90S` |
| S4 | A bare number for a duration | Refused, and told how | Read as seconds |
| S5 | Time text | UTC only, RFC 3339 with `Z`, from 1677-09-21 to 2262-04-11 | Offsets such as `+01:00` |
| S6 | File format number | Stays `poseidon: 1`, though `vec` stopped reading | `poseidon: 2`, which refuses every older file |
| S7 | A typed id, time or duration after a round trip | `to_yaml` writes it as text, and it reads back as a string until compile | Tags in the file: `!duration 90s` |
