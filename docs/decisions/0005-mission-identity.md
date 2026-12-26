# ADR 0005: A mission is a hash, a typed signature and a path per node

Dec 15, 2026 · @Devon Reed · status: accepted Dec 16 with PR 24. Calls marked **D** were made by Devon on decision cards, the rest were defaults Devon let stand

Closes R7, R8 and R14. Replaces "files put in the folder by hand" and the in-memory revision counter.

```mermaid
flowchart LR
  draft["Draft<br/>edited over the API"] -->|"save: expand, compile, hash"| rev["Revision<br/>patrol@3fa9c2"]
  rev --> store["State folder<br/>names and revisions"]
  rev -->|"start(hash, arguments)"| run["Running mission"]
  run -->|"live edit"| unsaved["New revision, recorded<br/>in the state folder"]
  run -->|"ends"| result["expected&lt;outputs, error&gt;"]
```

| # | Call | Decision |
| --- | --- | --- |
| 1 | Revision | **D** The hash of the tree's canonical form with every subtree pinned by its own hash |
| 2 | When it is checked | **D** At save: expanded and compiled against the catalog. A start names a hash and cannot return a validation error underway |
| 3 | Parameters | **D** A mission has an interface like a subtree. A start carries typed arguments, checked before flight. It ends with typed outputs or a typed error |
| 4 | What people see | `name@shorthash`. The library keeps the list of hashes per name, newest first. A start by bare name means the newest |
| 5 | Mission or subtree | One thing. `kind:` goes. Anything with an interface can be started or used as a node |
| 6 | Node address | The path of call-site node IDs, `4/2/7`. IDs are stored in the file and survive edits (R8) |
| 7 | Catalog drift | A revision records the hash of the type table and node manifests it compiled against. A Core with a different catalog compiles again before it accepts a start, and refuses at the start, not underway |
| 8 | Live edit | Makes a new revision, unsaved, written to the state folder. So a restart can resume what was flying, and `save` can keep it |
| 9 | Store | An interface of four calls: put, get by hash, list names, history of a name. A folder first. A database is another implementation. Replaced by row 15 |
| 10 | Delete | Removes a name, and no revision (row 22) |

## As built

Hash, store, `library/save`, `library/get`, node IDs and paths, and the arguments of a start are
built. So are the outputs of a mission that succeeded and the error of one that failed. The revision of a live edit (row 8) is kept as rows 38 and 39 say. Every start compiles, so the catalog's hash of row 7 is not recorded: nothing would read it.

| # | Decision | Why |
| --- | --- | --- |
| 11 | A pin is part of the node's type: `type: LoiterFor@3fa9c2...`. A bare name means the newest, and `save` pins it | No new field in the file, and `expand` finds a revision as it finds a name. The first digits of a hash do, as in the CLI |
| 12 | The canonical form is the file `save` writes, and the hash is of that text. Each literal is in its port's type: `2` for a float is `2.0`, `60s` is `1min`, a struct has every field | One mission, however it was typed. A file proves its own hash, whatever plugins a Core has, and a new field of the format is in the hash the day it is in the file. The price: a writer that lays out YAML another way gives the same mission another hash, so a test holds one hash fixed |
| 13 | The hash covers the name and the descriptions: all that the file says but its comments | A hash gives back one file. Under another name it is another mission |
| 14 | A subtree is compiled at save with its ports as keys | Its mistakes show where it is saved, not in the first mission that uses it |
| 15 | A revision is `revisions/<hash>.yaml` in the `state` folder, and a name is a small file of its own, `names/<name>`: who it is from, then the hash of each revision, newest first, and whether that is a mission or a subtree. A save writes the revision, then the name. A start reads the names only, and a revision is read when it is used | A start took about 1 ms for each small revision ever saved, and takes 35 ms now for 3,000 of them. A crash between the two writes leaves a revision without a name, which harms nobody |
| 16 | A revision that cannot be read, or whose hash is not that of its name, says so when it is used, and the name does not fall back to an older one. A damaged name file is reported, and the name means nothing until it is deleted and saved again. If no name can be read, the Core flies the hand-written files and saves nothing until the next start. A name file that changed since the start is not overwritten | A changed file is another revision. Until Dec 23, 2026 a mission whose newest revision needed a missing plugin flew as the older one, without a word. After a crash in flight the fallback tree must fly, whatever the disk does |
| 17 | While a hand-written file is there, its name means that file. At start it is saved, or made the newest again, and the Core's log says what it replaced. One that is no tree or does not compile is listed under its name without a hash, unless another file there is a tree of that name. If not even its `tree:` can be read, the name is the file's own | Putting a mission back in git must put it back on the vehicle, and a typo must not fly the version before it. The older ones start by `name@hash` |
| 18 | What a client saves over a hand-written file stays the newest until the file changes. The store keeps the hash of that file with the revision, in the name file as `over <hash>` | An old file nobody touched must not undo a save, and a changed file is someone's wish. Of a file that is no tree the hash is of its text, so any change to it counts. One write holds both, so no crash parts them. The log says which file is not flown |
| 19 | A mission that a client saves does not touch what flies: it is a new revision with a library ID of its own. If it is a revision that was edited since the start, the edits are dropped, by who may edit (ADR 0003 row P6), unless it is flying: then they stay, and the reply says so | A start must fly what was saved. A save is not an edit. `tree/edit` changes what flies |
| 20 | The fallback tree and a headless run use the hand-written subtrees only, by bare name | A client that saves a subtree must not change what flies when a mission fails |
| 21 | The hash is SHA-256, 32 bytes, from OpenSSL. **D** Dec 21. On the wire it is `bytes`, in a file and a file's name 64 hex digits | Tasking a peer and signing name a mission by it, so nobody may be able to make two missions with one hash. OpenSSL is what signing will need too. A type's hash stays 64 bits: it guards against accidents |
| 22 | `library/delete` takes a name, not a hash, and erases nothing. **D** Dec 23. The revisions of the name are in no list, a tree that is pinned to one still starts, and `library/get` gives its file by its hash until a clean-up (row 24a). Refused while a revision of the name flies, while a hand-written file has the name, uses it or cannot be read, and until the next start if this one could not read the store | Nobody has to know what needs a revision, so nobody can get it wrong: see "Tried and replaced". A hand-written file would bring the name back at the next start, or miss it. Of one that does not compile, every word counts as a name that it uses: at worst a delete is refused until the file is mended |
| 23 | A name whose hand-written file is gone at a start means nothing, and its revisions stay. The name file says `from file` or `from client`. A client's save over the file keeps the name, unless it is what the file holds | A mission that was taken away must not fly by its name. But a folder that was not mounted looks the same, so nothing is erased, and the name is back with its file |
| 24 | The Core erases no revision by itself. **D** Dec 23. A save is refused while the disk of the `state` folder has less than 64 MiB or 1,000 files left, and says so. A delete works down to the last few KiB, and a hand-written file flies all the same | A revision is a few kilobytes, so a disk fills by other means first. What is left is for the restart record, without which a Core does not fly on after a crash. Making room is row 24a |
| 24a | `library/clean` lists the revisions that nothing needs, and erases those of them that a request names. **D** Dec 23, older revisions of a name that is still there too. Needed are the newest revision of each name, what a hand-written file or a mission with edits holds or uses, the mission that a restart interrupted, and all that those are pinned to. Refused while anything flies, and while a file that says what is needed cannot be read. A name's record on the disk forgets a revision before its file goes. A hand-written file counts as it was at the last start, as everywhere else. While an erase is not over on a slow disk, a start or an edit of what it may take is refused, and all else still starts | It has to know what needs a revision, which went wrong four times (see "Tried and replaced"). Three things differ. It never runs by itself, and it erases nothing that the operator was not shown. The first version decided again at the erase what goes, in slices of half a second, and one that failed half way did not say what was gone. It looks at the files on the disk and takes every `@` and hash in them as a use, so a mission that this start left out counts, and one that does not compile. And where it cannot know, it erases nothing. Tried and seen to lose a confirmed edit: to allow starts and edits meanwhile, as what is needed is decided when the erase begins |
| 25 | An `id` is a whole number from 1 to 1,000,000,000. A node without one gets the next above the largest in its file, depth first, when the file is read, and `save` writes it in. An ID used twice is refused | A file typed by hand counts 1, 2, 3 and needs no IDs. What an edit adds counts on from there, so no ID comes back as another node |
| 26 | A path is a string, `8/3`: the ID of the node that uses the subtree, then that of the node in the subtree's file. It is the same on the wire, in an error and in the CLI. Empty is no node | One name for a node wherever it is met. A list of numbers has to be joined to be read, and compares worse |
| 27 | A tree with an `interface` is called a subtree. A start gives its inputs their values (rows 29 to 33). Every saved tree can be a node, but a hand-written file cannot use itself by its bare name, nor through another file. An old file's `kind:` is read and says nothing | Nothing a client saved is lost, and the file says one thing once |
| 28 | IDs are in the canonical form, so the hash of each hand-written file changed with them. At the first start after the update such a file counts as changed: it is the newest again, what a client had saved over it starts by `name@hash`, and the log says so | Once, and nothing is lost. To leave the IDs out of the hash would give two files one hash |
| 29 | A start is held to the mission's `interface` as a use is to a subtree's, by the same code (`expand`). An argument is put in the place of its `$name` as a literal, so each node's own check of it runs before flight. A left out input takes its default, or leaves the port it is passed to left out. `tree/get` has the default of each, so a client sees which are required. A node that refuses a value names the input it came from | One rule to learn, and no argument can fail a node in flight. As keys, a value that a port refuses would be found when the node runs |
| 30 | An argument is a value, never a `$key`, and `PortValue` on the wire cannot say one | A key is read again at each tick: `center=$nav.position` would drift with the vehicle, where the operator means where it is now |
| 31 | Arguments belong to the start, not to the mission: they are in no hash, `tree/get` shows `$name`, and `execution/state` has what the last start gave | One revision flies with many arguments, and an operator who joins late sees which |
| 32 | A live edit keeps the arguments: the edited tree, which still says `$name`, is expanded with them again. So a node that an edit adds can use `$name` too. To change a value in flight, `set` the port that uses it. An edit is held to what a save is, and in flight to these arguments too | What flies is always one tree and one set of arguments, also after an edit |
| 33 | A restart goes on with the mission (#35), from three things in one write: the hash of the tree that flew, the arguments as they were given, and the progress (ADR 0014, row 16a). The inputs left out are not saved: the hash fixes their defaults. The arguments are fitted to the interface again, and one that does not fit is a reason not to go on. After an edit the hash is that of the mission as edited (row 38). The fallback tree has no arguments | An edit changes the hash and never the arguments, so neither write depends on the other |
| 34 | A failed mission has one error, `MissionError`, that the Core fills in: the node, its type and a message. The cause stays beside it, in `MissionChanged`, and `execution/state` keeps the error until the next start | One answer for the CLI, a headless flight and a client that asks late. A mission gets an error of its own when one needs it |
| 35 | The node is the lowest that failed: from the root down, always the last child that failed in that same tick. A `Timeout` that is over, or an `Inverter` whose child succeeded, is itself the lowest. Of a `Fallback` whose children all failed it is the last. A node that threw is the one, whatever its children did. None if the mission ran past its time limit | The one that said no, not what was running then. A failure that its parent had got over is not in the way, and neither is one below a node that broke, such as a `Retry` whose `times` is 0. The message is the faults which that node reported in that tick, mostly none |
| 36 | A mission's output is a key of its own, `#found`, which the engine reads when the mission succeeds. They go out with `COMPLETED`, and `execution/state` keeps them until the next start. One that no node wrote is left out. So is one that takes them past 64 KiB together, which is a fault. A mission that fails gives none | It is `expected<outputs, error>`: one or the other. The mark `#` keeps the key apart from every key a file can name. A half-done result is not a result, and what a mission found on its way is for telemetry. Arguments have the same limit, and without one `execution/state` could grow past its largest reply |
| 37 | A headless flight takes the values as `input=value` words after its files, written as in a mission file and as `poseidon start` takes them. Row 33 still holds for the fallback tree | A mission can be tried in the simulator with the same words that later start it |
| 38 | An edit gives the mission its canonical file and hash, as a save would, and what flies is read from that text. When a mission with edits flies, whether it was edited in flight or before its start, that file is written to `revisions/` first, and then the record that names it (ADR 0014, row 16). It has no name: `library/list` does not have it, no bare name means it, and a clean-up takes it once nothing needs it. **D** Dec 23, 2026: an edit in flight that the disk refuses flies all the same, with a fault. **D** Dec 24, 2026: the edits need a quarter of what a save must leave free on the disk, 16 MiB and 250 files, so that a save cannot take their place, and an edit that makes the file larger than 1 MiB, the most that a Core reads, is refused | What flies is what a restart reads. A file that nobody names is what a crash between the two writes of a save leaves too, so nothing new is on the disk. An edit back to a saved mission has that mission's hash. The price: a mission with edits is held to the 1 MiB of a file, which a few edits could pass before |
| 39 | After a restart the edits belong again to the revision they were made to, which the record names too: the mission goes on under that library ID, at revision 2. **D** Dec 24, 2026: they are there as well if the Core stays idle or the fallback tree flies, so the next start of that revision flies them, and `restart_note` says so, or that they could not be read. The edits of any other mission are gone, as before. Edits that a save or a delete drops go from the record too, so that they do not come back at the next restart | The state names a mission that the list has, and shows it as edited. Tried on paper: a library ID of its own for the edited mission, which no list has, so a client could not say what flies. A node ID that an edit gave and another took away can come again after a restart, as only the nodes that are there count |

## Tried and replaced

**A library of 256 revisions that made room for itself, and a delete that erased** (rows 22 and 24
until Dec 23, 2026). Both had to know what still needs a revision. Each answer missed a case:

| What was missed | Found in |
| --- | --- |
| What the live edits of another mission use | #295 |
| What a mission uses that this start left out, for example without its plugin | #330 |
| A library folder whose disk came late, so that the Core knew of nothing | #304, #330 |
| What a hand-written file uses that does not compile | #361 |

Each was closed with one more list of what is needed, and #293 and #35 would each have added one.
The limit was also there to keep a start short, as it compiled every revision. A start that reads
none needs no limit.

**All in a file's name** (row 15 until Dec 23, 2026). A revision was `<name>.<n>.<hash>.yaml`, with a
mark for a hand-written or a deleted name. One write held everything, but to delete a name was to
write a revision again, and only reading every file gave the names. A `library/` in that form is not
read: nothing was released, and each start says so while it is there. Its missions are saved again by
hand.

**An interface for the store** (row 9). It had one class behind it for a week, and its calls changed
with most fixes. The class that owns the folder has few calls, and a database would take its place.

## Multi-agent

- "Does the peer hold this mission?" is one hash comparison (ADR 0002 takeover gap 3). If not, upload it, and the peer's save checks it against its own catalog.
- Tasking a peer is `start(hash, arguments)` under its authority, the same call an operator makes (ADR 0002 Q8, Q9).

## Contract changes

Triton: `library/save`, `library/get`, hash in place of library ID and revision, start arguments, result in `MissionChanged`. YAML: `id:` on nodes, pinned subtree hashes in the saved form, outputs in `interface`.

## Revisit when

- Hand-written files with no IDs or pins become a burden: today the Core assigns both at save. A node
  put in front of the others then takes their numbers, until the file has IDs.

## Small calls, confirmed by Devon on Dec 22, 2026

Of the rows above, this is **D** too:

- Row 18: what a client saved over a hand-written file is the newest until the file changes. The log says so at every start, not once.
- Row 22: a delete takes a name. Refused while a revision of it flies, and while a hand-written file has the name or uses it. That it erased the revisions too was changed on Dec 23.
- Row 23: the name of a hand-written file that is gone means nothing, and nothing is erased. The log says so at every start, not once.
- Row 24: 256 revisions over all names. Replaced on Dec 23.

These are new, each one **D**:

| # | Question | Decision | Instead of |
| --- | --- | --- | --- |
| S1 | Where revisions are kept | `revisions/` in the `state` folder. Without `state` the files are in memory only, and a client's save is refused | A setting and a volume of its own |
| S2 | A file that did not change, but uses a subtree a client saved since | Saved again at the next start with the new subtree, as its bare name means the newest | The mission keeps the subtree it had |
| S3 | Size of a save | 64 KiB of text, and as much with its aliases and pins written out, for every start reads it. A hand-written file may be 1 MiB | 1 MiB for both, which compiles for a second and more |
| S4 | Size of a mission with its subtrees written out | 10,000 nodes, 100 levels and about 4 MiB of keys, port bindings and node paths, when it is loaded and after an edit. One edit adds at most as much. Changed by #295 after Devon confirmed it: until then node paths did not count, and an edit was checked after each op | Nodes only: a few lines then take gigabytes |
| S5 | What `poseidon trees` lists | The newest of each name, how many older ones it has, and how many revisions have no name. `--all` lists every revision, and says which is the newest, the hand-written file's and edited | Every revision always |
| S6 | Missions with edits that are kept at once | 16, each of which may take several MiB, and up to 32 with those that were edited in flight, so the mission that flies takes an edit however many were edited on the ground. An edit of one more is refused, and the refusal names the 16 and how to drop the edits of one. A mission that was only read is not kept: it is made again when asked for | A limit in bytes over all of them, which a person cannot foresee |
| S7 | Names of saved trees | 1 to 64 letters, digits, `_` and `-`. A file with another name is reported and left out | Any text, with a rule to write it as a file name |
