# ADR 0022: Poseidon C2, the operator station, is a program without an engine

Dec 23, 2026 · status: accepted, step 1 being built. Rows marked **D** are the maintainer's calls, the
answers to the questions of the design page. The rest was on that page, and the maintainer raised
nothing against it, but for three defaults added here: row 5, row 4a, and that planning comes into
the first slice, before the mesh. The page had it last. Breadth first is read so

One operator sees every robot that anyone can reach, gives it work, and understands what went
wrong. Poseidon C2 is the most capable client of Poseidon, and no robot depends on it.

Replaces the lines on a ground station in ADR 0019, which had it as a Zenoh client, or as a Core
without a mission where it has only a modem.

```mermaid
flowchart LR
  page["Web page<br/>map, trees, plans"] <-->|"Triton messages"| c2
  subgraph c2["poseidon-c2"]
    bridge["Bridge, drafts, plans"] --- mesh["core_team<br/>mesh"] --- links["Link plugins"]
  end
  links <--> r1["Robot"]
  links <--> r2["Robot"]
  r2 <-->|sound| r3["Robot"]
```

## What it is

| # | Question | Decision | Instead of |
| --- | --- | --- | --- |
| 1 | The program | **D** One of its own, `poseidon-c2`, built from the Core's libraries: Triton, mission files, types, the mesh and the link plugins. No engine, so nothing on it can fly | A Core without a mission, which brings a watchdog and a restart policy it must not use, and which others take for a robot. A page that talks to each robot, which cannot use a radio or a modem and passes nothing on |
| 2 | The browser | It talks to its own `poseidon-c2` only, in Triton's messages, with code generated from `triton.proto`. So there is no second API | A Zenoh client in the page: a router with a plugin of exactly its build beside it, and no modem |
| 3 | What it can do | Nothing that another client cannot. What it needs goes into the public API first, so a script or an agent on board has it too | |
| 4 | In the mesh | A participant with a number and an ID, as a robot, and no mission, so no role. Traffic goes through it when it is the cheapest path, by the rules of ADR 0019. What it passes on needs no rule of its own | A role or a setting for a hub |
| 4a | How values reach it | It has no tree, so the values that robots share come to it in room that is left (ADR 0019 row 20). What it needs sooner it asks for over the API, as any client does (ADR 0020 row 15, #162). Open until step 2: how it gets that sooner from a robot that only others reach. Either the request goes through them (#191), or `poseidon-c2` says what it reads. A robot says that by a bit beside each key it shares itself (#51), so `poseidon-c2` would have to list the same keys as the robots, with the same types | |
| 5 | Who can open the page | Only its own machine, until names are proven (#56). Whoever reaches the page commands the robots | |
| 6 | Where the code is | **D** In this repository. The page is TypeScript, a second language for the tools and CI. In return a change of the API and of the page is one PR | A repository of its own |

As built (`poseidon-c2`):

| # | Question | Decision | Instead of |
| --- | --- | --- | --- |
| 2a | A request from the page | An HTTP POST to the operation's own key, with Triton's bytes both ways. The program reads neither. It takes a key only if `triton.proto` has the operation and it names one robot, as a wildcard would stop every one of them | A request of our own around each message |
| 2b | What a robot publishes | One stream of server-sent events for all robots, each with its key and Triton's bytes as hex. A browser holds six connections to one server, so a stream for each robot would leave none for a stop. What a slow page does not take is dropped, the oldest first, and the sequence numbers show it | A WebSocket, which the packaged cpp-httplib 0.26 does not have |
| 2c | Who finds the robots | The page: a robot is there once its summary is heard | A list that the program keeps |
| 2d | Who sends again | The page, under the same request ID. The program asks once, waits as long as the request's `Prefer: wait=<seconds>` says, 99 at most and 5 without it, and says when no answer came | Retries in both, which multiply. A fixed wait of 2 s: over 20 kB/s a failure record needs 12 s, and no number of retries got it |
| 2e | The HTTP server | cpp-httplib: one Ubuntu package, small, and it serves files too. Each open connection takes one of 64 threads, and a page's stream keeps its own for as long as it is open. So the 33rd page is refused, and threads stay free for a stop. A client with a connection timeout of 1 s or more looks up addresses on a glibc thread, which crashes ThreadSanitizer, so the tests give that time in microseconds | Boost.Beast: no thread for each connection and WebSockets, for several times the code of our own |
| 2f | Where the page is | In `share/poseidon-c2` beside the program, or the folder `$POSEIDON_C2_PAGE` names. Without a page it does not start | |
| 5a | How row 5 is held | It listens on 127.0.0.1, and refuses a request whose `Host` is not this machine or whose `Origin` is another page. Without that any web page open in the same browser could send a stop or a start. No other site may show it in a frame, where a click could be stolen. An address on the command line changes where it listens and nothing else. It is for a container, whose port is then published on 127.0.0.1. Listening wider lets in any program on the network, which can write any `Host` it likes | A password, which proves no name to a robot |
| 5b | How long a connection lives | One request. The server refuses another page's request without reading its body, and took what was left of the body for the next request. A page writes its body itself, so it hid a stop in one, and the robot stopped | Closing after a refusal only, which leaves every other way to an unread body |

As built (the page, `apps/poseidon-c2/page`):

| # | Question | Decision | Instead of |
| --- | --- | --- | --- |
| 2g | What it asks for, and when | One round for each robot, every 0.5 s: who it is if its boot is new, every value, then the mission if that changed. What fails is asked again in the next round. A silent robot is asked nothing | A timer for each question, and a retry for each |
| 2h | A fault that it did not hear | It counts: the summary has the number of faults since boot, the page lists those it heard and says how many are not listed. The mission and who holds control are in every summary, so a lost event changes neither. The sequence numbers are for the live tree (row 2q) | A check of every sequence number, which also reports what nobody would have seen |
| 2i | When a stop is confirmed | By its reply, or by a summary in which nothing flies. From then on it is not sent again, for a second stop would end the mission that somebody starts next. After anything else, an error too, it is sent again under its own request ID, for 30 s. Then the page says that the robot may still be moving. An open stop shows beside the button, which stays in view, and in the list of robots | A stop that ends with the first error. One state for every press: the late reply to an old stop confirmed the next one while the robot flew |
| 2j | How many tabs | Two. A browser holds six connections to one server for all its tabs. Each tab's stream keeps one, and all tabs together have at most two other requests open, a save, a start and control among them, so two are left for stops: one to a robot that hangs does not hold up the next. A third tab waits until one is closed. The price: while a robot hangs, every second read of the others waits behind it, up to 5 s, and with three hanging a value got 9.8 s old. With stops open to two that hang, the next stop took 1.8 s. A start that still waits for its place when Stop is pressed never leaves the page | Save, start and control beside the two: four presses of "Take control" at a robot that hangs held a stop for 4.0 s. No limit: with six tabs a stop never left the browser. Three tabs with three reads each: with one robot hanging, the stop of another took 4.3 s. A stream only for the tab in front, which loses the text of the faults that the others would have heard |
| 2k | How old a value is | Its age when read, plus the time since. So the values of a robot that went silent grow old on the page | The age as the robot gave it, which stays at 0 s when the robot is gone |
| 2l | Which robot the page opens on | The one in the address, `#<id>`, where the page puts the chosen one. So a reload stays on it, and it can be stopped even if it was not heard since. Without one: the first by name of those heard in the first 2 s | The first one heard, which put another robot's Stop there at every second open |
| 2m | Where a robot is on the map | At the first telemetry key in its own list whose type has a `latitude` and a `longitude`, so the page knows no vehicle. A robot that has lost its position stays at its last one, marked with its age once that is over 3 s, whatever the reason, and never moves to another key's. What is no place on Earth is none | A key by its name, which only one domain has. The first such key that has a value: a robot that loses its own position would jump to its home, or to whatever else it reports |
| 2n | Its track | Every place since the page was opened, up to 7,200. Past that every second one goes, from the whole track alike, so it gets coarser and never loses its start. Of a track with very many breaks the oldest lines go. The line breaks where the robot was silent, did not answer, had no position, had not written it for 10 s, or restarted | The last half hour only. One line through everything, which draws a way that nobody saw. Halving what was halved before: after a day the first 17 h were one straight line |
| 2o | The map | MapLibre: a globe that is flat from about zoom 12 on. The coast is Natural Earth, 1:10 million, in the page's own files, so it needs no internet. It is rough and leaves small islands out, which the page says under the map (#568). Its land is joined across the date line, which drew false land over the Atlantic until each shore was laid on one side of it. It ends at 85.05 degrees north and south: a robot beyond that is named under the map, and has no track there. Without the coast file the robots are on it all the same. Without WebGL 2 the map says why, and the rest of the page works. The page's policy allows images from `data:` for it, the icons of its buttons, and nothing for workers or styles: it ran in Chromium without | A shore 100 m exact, from OpenStreetMap: one file of 117 MB, which has to be cut into tiles first |
| 2o1 | Which way a robot goes | **D** A line from the bow for the heading, and a dashed one for the course, as long as the way of the next minute, or of another time (row 2p3). Zoomed out, below zoom 14, it is a dot. The course is worked out from the places of the last 5 s, so every robot with a position has one. Slower than 0.2 m/s it has none, as that is mostly the noise of the position. A jump of the position, as when a vehicle surfaces and gets a fix, gives a false course until it is 5 s old. Where the two lie on each other the course shows on both sides of the heading. A robot whose position is over 3 s old is a dotted ring without lines, also if its heading goes on | A dot at every zoom, which only the track gave a direction. A course from a key, which few robots report |
| 2o2 | Which key is the heading | `nav.yaw`, by its name: radians clockwise from true north (ADR 0021 row 10). One function, `headingKeyIn`, knows it, until a key can say itself that it is a bearing. A robot without it is a ring, with its course | An arrow from the last places alone, which is wrong for a vehicle in a current or one that holds its place |
| 2p | A choice, and robots close together | From the list of robots the map flies to the chosen one, again at each press. On the map only the panel changes. No name covers another name or another robot: it moves down until there is room, so robots in one place are a list beside one dot, each to be clicked. The name of a robot with a direction stands below it, on the side that its lines and its track leave free | A map that follows the robot, and cannot be moved while it does. Names on top of each other: of three robots in one place the third could not be chosen, and the age of one stood beside the name of another |
| 2p1 | How much room the list of robots takes | At most 40 % of the window, or 25 % of a narrow one, where the map stands between it and Stop. Then it scrolls, and a name is cut after 40 characters. So Stop stays in view whatever the robots are called and however many there are | A list as tall as it gets |
| 2p2 | How it looks | **D** Modern, in light and dark: panels on a quiet ground, the font of the docs site, and one rule in `style.css` for every button and field. It starts as the system is set, and the button for the other theme is remembered. The map has colors for both. A browser that keeps no settings only forgets the choice | The colors and the road-sign font of a sea chart, which looked dated beside Groot2 |
| 2p3 | Settings | **D** A menu of their own, for the history, heading and course lines, the theme and the layout of the tree. The browser remembers them. The history line shows all of the track, or its last 5 or 30 min, counted back from the last place, so a lost robot keeps its way, and the page keeps the whole of it either way (row 2n). The menu never covers Stop or the map: it lies over the lower part of the panel, and in a narrow window it takes the place and the height of the list of robots until it is closed, but for the robots with an alarm. The note under the map names the lines that are off, as a robot without a course line looks like one that stays | A menu that opens under its button, which is where Stop is. Settings kept in the station, which another browser would share |

The live tree (`live.ts`, `tree.tsx`):

| # | Question | Decision | Instead of |
| --- | --- | --- | --- |
| 2q | How a status stays right | The page follows the events by their sequence numbers. After a gap, or with a summary that is ahead, it keeps what comes later, asks `execution/state` in its next round, and goes on from there | A read of every status in each round: for a tree of 500 nodes that is all of them twice a second, for the few that changed |
| 2r | A result that may be old | **D** The outline is the status: green is done, red is failed, a turning yellow line runs, and grey was stopped or not asked yet. Green and red have a sign too, and the word stays, for who cannot tell them apart. The tree of a silent robot stands still, as nobody knows what runs in it now. The engine stops a running node in the tick that does not reach it, so what turns runs now. Any other result stays until the node is asked again, and the page says so | Which nodes each tick visited, on the wire as in `execution/failure`. It would tell an old result from a new one, for a change of `status/events` and more to send in each tick. Filled for what runs, and an outline for any older result: the color of the outline said less than it could |
| 2s | The tree itself | Read again when a mission starts or an edit changes its revision, with `catalog/nodes` for the names of what its ports hold. The values are read before the state and the trees, so neither holds them up. A tree that is gone, because the mission was deleted, is asked for once, but while the mission itself flies the page asks until it has the revision that flies. When the fallback tree flies, that tree shows, and the mission keeps its name above it. `tree/get` has the edits made after a mission ended too. If the revision is not the one that flew, the page says so and leaves the results out | The tree in every round |
| 2t | How it is drawn | React Flow, only the nodes in view, from left to right or from top to bottom, which the page remembers (**D**). `Sequence`, `Fallback` and `Parallel` have a shape and a color of their own, an arrow, stairs and a parallelogram, as the set is closed (**D**). A composite that the page does not know is a plain box. A tree that fits at a zoom of 0.55 is seen whole. Of a larger one the view goes to what runs, and goes on when that leaves it, until the person moves the view. A click on a behavior under "Running now" goes to it, and the view follows again. The page works the view out itself: React Flow fits only nodes it has drawn, and with only those in view drawn, a tree with none in the first corner stayed an empty box. The wheel scrolls the page, and Ctrl with the wheel zooms. The price: the script grew from 326 to about 580 kB, 185 compressed, and 19 packages came with it. The places of the nodes are worked out by about 20 lines of our own | Our own SVG with a scroll bar: no package, but panning, zooming, drawing only what is in view, and later the drag and drop of the builder (#486) would be ours to write. A layout package such as dagre or elkjs, for a tree that needs no more than a row for each leaf |

Looking back (`record.ts`, `look-back.tsx`):

| # | Question | Decision | Instead of |
| --- | --- | --- | --- |
| 2u | How the page gets the record (rows 13 to 14g) | When the person asks for it, the last 10 ticks first, then four times as many each time, until it has all. It shows what it has meanwhile. It stops when four times the last wait is over the 5 s of a read. Over 20 kB/s, 10 s of the demo's keys were there after 4.8 s, the failure itself after 1.3 s. Over 8 kB/s it stopped at the last 3.9 s, and the page says so. The price: a third more is sent. A record over 16 MiB is shown as far as it fits, if the last 10 ticks do. "Back to now" ends the asking, and so does a newer failure: what is looked at stays | All of it with a wait of up to 99 s, which keeps one of the two reads (row 2j) from every other robot for as long |
| 2v | What stands at a tick | The page works it out from the first tick on, at each step: about 20 ms for 600 ticks of 5,000 nodes and 200 keys, which are written in each. The tree and the keys are as they were at the end of the tick. Beside the tree is each node that changed, in order, with what its ports held just then, by the rules of row 14g, so a condition that failed on 3 shows the 3. A node that the tick did not reach is pale | The state of every tick kept, for a step that is quick without it |
| 2w | Where it failed | The node that `MissionError` names, by the same rule: from the root down, always the last child that failed in the last tick. The view goes there. Where no node failed the mission, as past its time limit, the page says why above the tree. Until the record has that error (#565) the page works the node out itself, and cannot tell that a node threw | Every lowest node that failed. Under a `Fallback` that is each of its children, and the view went to the first, where `poseidon state` names the last |
| 2x | Beside what is live | It takes the place of the live tree, the values and the faults until "Back to now". The mission of now, Stop and the button for the last failure stay above it, as a newer one may have come. A record that cannot be drawn hides nothing else. The page keeps the record while it is looked at, also when the Core that had it is gone | Both trees at once, and one of them old |

Building (`draft.ts`, `mission-file.ts`, `editor.ts`, `builder.ts`, `builder-view.tsx`, `library.tsx`):

| # | Question | Decision | Instead of |
| --- | --- | --- | --- |
| 2y | Who says if a mission is right | The robot, 0.3 s after the last change, by `library/check` (#486). The page marks each node that an answer names, until the next answer. It finds the node in the answer's text (#605). A lost answer is asked for again in the next round, as in 2g. It looks at one thing itself: a bracket or a quote without its other half, which would run on into the next node, so the robot would blame that one | Rules of the page's own for ports and children, which drift from the Core's |
| 2z | What a draft is | The mission file in parts: nodes with an id, and each port as the text a file would have. A key that only an output of the mission writes is declared with that output's type, and the page says that it is new, as it may be a typing mistake | Triton's `NodeDefinition` with typed values, which needs a form and a reader for every type. The text is what `poseidon set` and the files take |
| 2aa | How a tree is put together | A node is dropped inside, before or after another by where on it the pointer is, from left to right in a vertical tree, and a click adds one inside the chosen node. Moving one needs a drag (#606). A second behavior beside a lone one makes a `Sequence`. A node that takes children goes around the root when it is dropped before it | Loose nodes and lines drawn by hand, as in Groot2: more steps, and a draft that is often no tree |
| 2ab | What an undo takes back | One change of the draft, of the last 100. All that is typed in one field, until it is left, is one | Each letter as a change, which made an undo useless after a word |
| 2ac | How the page holds control | The person types their name once and presses "Take control". Every request then has that name, and the rounds of row 2g renew the lease, so it lapses once the page is closed (row 7). The name is kept once a robot has granted it control, for the next visit too | A timer that sends `authority/renew` |
| 2ad | Save and start | Two buttons. Only what is on the page as it was saved can start, and only while the robot still has it as it was saved: the page asks for its name and revision first. Nothing starts while a stop has no answer yet. Each press is a request of its own, and a start of a mission that flies already changes nothing. A restart of the Core takes the saved number away, as that Core would give it to another mission. A start without an answer says that the mission may still start, and that Stop takes that back. A refusal shows while the draft, the holder or the mission that it was about is the same | One button, which also changes what is saved. No question before a start: an edit by somebody else flew in place of the mission on the screen. One request ID until an answer comes: after a lost answer and a stop, the next press got the kept answer of the first, and nothing flew |
| 2ae | What opens (#599) | The file that `library/get` has, read by the `yaml` package. Each port keeps its text, and each node its number. A subtree stays at the revision that the mission was saved with. What the page has no field for yet, `role`, `fallback`, the interface and the declared keys, goes back as it came, and the page shows it. So does a port that only the older revision of a subtree has (#294). "New" starts without them. A key that the file writes to and does not declare was the vehicle's, so the page does not declare it, and the robot refuses the mission if the vehicle has it no more. A file with anything else in it is not opened. Tried with 14 files of a real Core, the demo's among them: opened and saved again, each got the same hash. The price: 32 kB more to load, compressed, and 0.9 s for a file of 9,000 nodes | `tree/get`, which has the edits, but not the role, `fallback` or the declared keys, and has subtrees written out. A reader of our own for the one style that the Core writes: less to load, and wrong without a word once that style changes. To drop what the page does not know |
| 2af | What was on the page | An opened or a new mission takes its place as one change, so an undo brings it back, for the next 100 changes as any other. The page says so | A question before each opening, also where nothing would be lost |
| 2ag | When somebody else changed the mission | Before a save the page asks `library/list` what the newest of that name is. If this draft does not come from it, going by the list that the person chose from, as it was saved, edited or deleted since, or as a new draft has the name of another mission, nothing is saved. The page says what the robot has, and "Save all the same" saves. The other one stays in the list as an older one, which can be opened too. Open until a save can name the revision that it replaces (#651): a save by somebody else in the moment between the two requests | A save that puts the draft in front of the other without a word. A comparison when the draft is opened only, which misses what comes while the person works on it |
| 2ah | Edits made on the robot | `library/get` does not have them, so the page says that the draft is without them, and that mission cannot start from the page until it is saved: the robot would fly the edits. While that mission flies a save keeps them, so then the page asks for another save after a stop | To open the file and be silent about them |

Editing what flies (`editor.ts`, `flight-edit.ts`, `changes.ts`, `port-text.ts`, `flight-edit-view.tsx`):

| # | Question | Decision | Instead of |
| --- | --- | --- | --- |
| 2ai | What opens (#600) | The tree that flies, by `tree/get`, so with the edits it has, at the behavior that runs. Its declared keys, `role` and interface come from its saved file, for `library/check` only. It is a draft beside that of the builder, with the same bench, so neither takes the other's place | The saved file, which is without the edits (row 2ah): the page would show another mission than the one that flies |
| 2aj | What goes out | On "Send" the difference, as one `tree/edit` made to the revision that the page shows (row 8). A node that is moved, or of another type under its number, is a new one, as the robot stops the old one and starts it from its beginning (#127). The first node stays. A port that was not touched is not sent, and one that was goes as the page reads its text, by the rules of a mission file, after `library/check` took it | The whole tree. A save and a start, which begins the mission again |
| 2ak | What the operator sees before that | Each change, from what to what, and what it does to what runs now: stopped, stopped and started again, or only counted from the next run. Where what runs is taken away it says that the mission ends if nothing is left to run. It follows the mission while they look. A mission may go on between the look and the press | A question at each send |
| 2al | An edit without an answer | It is sent again under its own request ID, each second in which the robot is heard, for 30 s, but not after a stop. Nor to a Core that started again since: it knows no request from before, and its revisions begin anew, so the edit could count twice. Then the page says that the robot may fly it. The next press sends the same one, which counts once, also when the mission has moved on: the answer then says whose the new revision is. What is typed meanwhile stays a change | A new edit for each press: the second is refused as made to an old revision, and nobody knows whose the new one is |
| 2am | Once the robot took it | From the answer on, the page counts what it sent as flown, also if the mission ends or somebody else edits it before the page reads it again. Then it reads the tree and goes on from that, with the robot's numbers and texts, and so does each step of the undo. So an undo after a send is a change to be sent | To tell from the next tree what became of the edit: an edit that ended the mission, or that another one followed, showed as not sent |
| 2an | When somebody else changed the mission, or it ended | Without changes on the page it shows what flies now. With some it keeps them, sends nothing, and says what is new on the robot. The person drops theirs to go on. After a restart of the Core that flies the same tree on, they can still be sent. An edit that came after the end is kept by the robot for the next start, and the page says so | To put both together: two changes that are each right can be wrong as one, and nobody looked at that one |

The packaged cpp-httplib is a compiled library, and its header changes the size of its classes with
the options it was compiled with. Linked without them, it ran out of memory in its first call. So the
flags come from its `pkg-config` file.

## How an operator works

| # | Question | Decision | Instead of |
| --- | --- | --- | --- |
| 7 | Who holds control | **D** The person at the page, by their name in the robot's authority file (ADR 0003). `poseidon-c2` renews the lease while their page is open. Once it is closed the lease runs out | The station: several people would share one name, and no event could say who did what |
| 8 | A change to a mission that flies | **D** It is a draft until the operator sends it. Then it is one edit, which applies whole or not at all (ADR 0013) | Each drop flies at once, half-finished changes too |
| 9 | A plan across roles | **D** A file in `poseidon-c2`: which role flies which mission, on which robot, with which arguments. The Core does not know it. Robots work together by reading keys of a role, as before | A plan that the robots know, to share out roles when one is lost. That is tasking, #52 |
| 10 | A start of a whole plan | One start for each robot. The operator sees who flies, who refused and who has not answered. It stops nobody by itself | All or nothing, which a mesh cannot promise |
| 11 | Before that start | Each key that a mission reads from a role is shared by a robot that has the role in the plan: by its mission, or by a plugin, as `nav.geo_position` is (ADR 0019 row 21). Else the plan is refused | |
| 12 | A slow path | As ADR 0020 has it: what does not fit is shown with the time it would take. Every value has its age, and a stop is "not confirmed" until the robot says so | |

## Looking back at a failure

| # | Question | Decision | Instead of |
| --- | --- | --- | --- |
| 13 | What a robot keeps | **D** The last minute, always, in memory. A limit in bytes, a default, makes it less where values are large. It freezes when a mission fails, until the next failure. A crash of the Core loses it | On disk at each failure: files that only an operator may erase pile up. Only when turned on: the failure that matters is the one nobody expected |
| 14 | Where | A recorder in the Core, beside the engine (#484). It keeps the events that the engine hands out after each tick. The blackboard still has one value for each key and no history, and no node can read the recorder | A history on the blackboard |

Tried in a scratch copy, on the demo mission with a small battery:

| Measured | Result |
| --- | --- |
| 600 ticks, 14 keys written in each | 88 KB, 24 KB compressed |
| Values rebuilt from it and compared with the engine's own | 495, none wrong |
| Over sound at 100 bit/s | 2 h, or 33 min compressed. So it is for a fast link |
| Of the 8,411 events, those not a value | 11. What costs is the values, not the tree |

It also showed a gap: a node keeps its last status until it is asked again, and no event says which
nodes a tick visited. A live tree would show results that are old. So the engine tells that first
(#483).

As built (`FailureRecorder` in `core_engine`, `execution/failure` in Triton, `poseidon failure`):

| # | Question | Decision | Instead of |
| --- | --- | --- | --- |
| 14a | Where a record begins and ends | At most 600 ticks of one mission, and not of what flew before it. The last tick ends where the mission failed, before the fallback tree has its first tick, so the record has the mission's own keys and commands as they were | The last minute of the robot, with other trees in it, and in the last tick the commands of the fallback tree |
| 14b | What counts as a failure | A mission that fails. A stop, a success and a fallback tree that fails leave the record as it is | The fallback tree too, and its record takes the place of the one that says why it flew |
| 14c | The limit in bytes | 32 MiB for a record, and there are two at most: the last failure's and that of the mission that flies. Past it the oldest ticks go, and the tick of the failure always stays. The tree that a start or an edit brings counts with its tick, but for the mission's keys, which its edits share | Values alone: 600 edits of a mission of 9,000 nodes took 1.1 GB, and the tick of the failure 1.7 s. Counted, 36 MB and 20 to 40 ms |
| 14d | How it keeps a tick | The engine's events as they are, sharing each value with the blackboard. `Replay` puts them into the blackboard's own slots, so there is one read rule | Packed as on the wire: a thirtieth of the memory, and work in every tick for what is hardly ever read |
| 14e | What a reply has | The first tick has the tree, every key and every status, and a later one only what is new in it. Writes, statuses and faults go in the order they happened. The Core works that out when a client asks, beside the tick: 0.3 MB in 30 ms for 14 keys, 2 MB in 170 ms for 1,000 nodes and 100 keys, in a debug build | Every value in every tick: ten times the size for keys that seldom change. First the values went as they were at the end of the tick, and a condition that failed on 3 showed the 0 that a later node had put there |
| 14f | A record too large for a reply | It is refused above 16 MiB, and a client asks for the last ticks only. Over a slow link that is also the way | Pages, which would have to hold on to a record that the next failure replaces |
| 14g | What the command prints | Each node that changed, and what its ports held then, but for those of a composite, which only say how it goes through its children. Of the first tick, the nodes it reached. An edit has a line of its own | Every tick in full: 600 of them, most alike. Ports of leaves only: a guard or a timeout that failed did not say why |

| Mission | Each tick | At a failure | Memory |
| --- | --- | --- | --- |
| 14 nodes, 14 keys written in each tick | 3 µs | 1.4 ms | 3 MB |
| 1,000 nodes, 100 keys | 16 µs, of a tick of 60 | 9 ms | 22 MB |
| 9,000 nodes, 1,000 keys | 0.4 ms, of a tick of 1.4 | 26 ms | 41 MB, at the limit: the last 10 s |

## Order of building

**D** Breadth first, as the Core was built: each part in a thin form before any is made good, so that
wrong assumptions show before there is much to change.

| Step | What | When |
| --- | --- | --- |
| 0 | **D** A client reads values (#162), and the recorder (#484), for which the engine first says which nodes a tick visited (#483). Both are of use without Poseidon C2 | Before the new year |
| 1 | A thin slice through watch, build and plan (#488). **D** Watching and looking back come first in it. It reaches a robot as a Zenoh client | Being built, for 1.0.0 |
| 2 | Its own links and the mesh, so that one station reaches every robot | Once robots pass on values (#190) and commands (#191) |

The builder and the live tree take Groot2 as their reference (**D**). Taken in step 1: MapLibre for the
map (row 2o) and React Flow for the trees (row 2t). To try: detailed map files kept on the machine for
use at sea.

## Revisit when

- A browser's own needs, such as many pages at once, make the bridge more than a pass-through.
- Two operators want to work on one robot at the same time.
- The recording of a robot that crashed is missed: write it at the failure (row 13).
