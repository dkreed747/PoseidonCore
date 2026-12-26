Operate a mission
=================

You have a mission file and a Core that stays up. This page saves the mission on that Core, flies it,
changes it in flight and stops it, all from the command line and without C++. The vehicle is a simulated
one, in real time. CI follows this page.

Serve a Core
------------

.. include:: /clone.inc

From the clone's root, start a Core:

.. literalinclude:: ../../../demo/operate.sh
   :language: sh
   :start-after: # docs: serve
   :end-before: # docs: end serve

Make a short name for the command line client, which runs in a container too:

.. literalinclude:: ../../../demo/operate.sh
   :language: sh
   :start-after: # docs: poseidon
   :end-before: # docs: end poseidon

A new terminal needs both again, ``POSEIDON`` and this function. Your commands are given in the name
``station-1``. On another machine set ``POSEIDON_AS`` to another name first, such as ``station-2``: who
shares a name shares control. Now see who answers:

.. literalinclude:: ../../../demo/operate.sh
   :language: sh
   :start-after: # docs: cores
   :end-before: # docs: end cores

It prints the Core's name, ``auv1``, its ID and its version. To see it in a browser too, on a map, with the live tree,
every value and a button that stops it, run ``docker compose -f "$POSEIDON/deploy/compose.yaml" up --detach poseidon-c2``
and open http://localhost:8600. In a large tree the view follows what runs, until you move it: drag it, or zoom with
Ctrl and the wheel. A click on a behavior under "Running now" goes there, and the view follows again. Rest the pointer
on a node to see its ports.

On the map, the line from a robot's bow is its heading. The dashed line is its course, as far as it goes in the next
minute at its speed of now. They differ in a current. Rest the pointer on a robot to read both. Zoomed out, robots are dots.
The settings, at the top right, turn each line off, and change how far the history
and the course go. Escape closes them.

"Build a mission" on that page makes a new one: drag nodes into a tree, and write their ports as in a mission file.
The robot says after each change whether it can fly it. Undo takes back the last change. To save and
start it, take control there with a name of ``deploy/config/authority.yaml``.

Only who holds control of a Core saves, starts and changes missions, so take it:

.. literalinclude:: ../../../demo/operate.sh
   :language: sh
   :start-after: # docs: take
   :end-before: # docs: end take

Who may is in ``deploy/config/authority.yaml``.

Save a mission
--------------

Work in a folder of your own, beside the clone, with the mission of :doc:`mission`:

.. literalinclude:: ../../../demo/operate.sh
   :language: sh
   :start-after: # docs: folder
   :end-before: # docs: end folder

Save it on the Core:

.. literalinclude:: ../../../demo/operate.sh
   :language: sh
   :start-after: # docs: save
   :end-before: # docs: end save

The client is in a container and does not see your files, so the shell hands it the file, with ``<``. It
prints ``auv1: first@6c0da8 is saved``. The name is the ``tree`` line's, not the file's. The digits stand
for the content, so yours can differ, and every other content is another *revision*.

The Core checks a mission when you save it, and keeps none that it cannot fly:

.. literalinclude:: ../../../demo/operate.sh
   :language: sh
   :start-after: # docs: refused
   :end-before: # docs: end refused

This is refused with a line for each mistake: :doc:`refusals`.

In ``first.yaml``, change ``speed: 1.5`` to ``speed: 1``. Save it again, and list every revision the Core has:

.. literalinclude:: ../../../demo/operate.sh
   :language: sh
   :start-after: # docs: again
   :end-before: # docs: end again

Fly it and follow it
--------------------

Every node has a number, by which you follow it and change it:

.. literalinclude:: ../../../demo/operate.sh
   :language: sh
   :start-after: # docs: tree
   :end-before: # docs: end tree

In a second terminal, start the mission. A bare name is the newest revision:

.. literalinclude:: ../../../demo/operate.sh
   :language: sh
   :start-after: # docs: start
   :end-before: # docs: end start

It prints each change, by the number of the node, and ends with the mission, which takes about a
minute and a half. The command succeeds only if the mission does. Without ``--watch``, ``start`` returns
at once.

See where the vehicle is
------------------------

In the first terminal, list what the vehicle tells about itself, and read some of it. Each is a *key*:

.. literalinclude:: ../../../demo/operate.sh
   :language: sh
   :start-after: # docs: keys
   :end-before: # docs: end keys

``read`` prints each value and how old it is, such as ``engineering.battery=0.99  0.1 s old``. To follow
them beside the tree, name them to ``watch``. Ctrl-C ends it, and the mission flies on:

.. code-block:: sh

   poseidon watch nav.geo_position engineering.battery

It prints them once a second. ``--every=5`` in front of the names makes that every five seconds.
A value older than a second has its age behind it.

To keep the flight, write it to a file. Do this in a third terminal, in the same folder, while the mission
flies or before you start it:

.. literalinclude:: ../../../demo/operate.sh
   :language: sh
   :start-after: # docs: track
   :end-before: # docs: end track

``track.csv`` gets a row a second: the time, the keys, and the behavior that runs. The command ends with the
flight. After a failure that is the end of the fallback flight, or your next ``start``. If the Core
does not answer for a while, the track has a gap and goes on.

Change a leg in flight
----------------------

While it is still on its first leg, node 2, bring the target nearer, in the first terminal too:

.. literalinclude:: ../../../demo/operate.sh
   :language: sh
   :start-after: # docs: set
   :end-before: # docs: end set

It answers ``live``, and prints the node as it is now. ``longitude`` was not named, so it stays. The vehicle
turns to the new target at once, and the mission goes on from there to its end.

The ``revision 2`` in its answer is not the digits of a save. It counts edits: 1 is the mission as saved,
and each edit adds one.

- A value is written as in a mission file. Quote one with braces, for the shell.
- One that the mission cannot fly with is refused, and the mission flies on as it was.
- To fly a leg at an altitude and no longer at a depth, take the depth away with ``~``, or it stays:
  ``poseidon set first 2 'level={altitude: 5, depth: ~}'``. The edit is accepted even where ``nav.altitude`` has
  no value, and then the leg fails.
- A leg that has ended is not flown again. The change is for its next run.
- On the page of Poseidon C2, "Edit the mission that flies" changes the tree as in the builder. It says what each
  change does to what runs now. Nothing goes to the robot until you press "Send", and then it is one edit.

Keep the change
---------------

The edit is on the Core, not in your file. The next ``start first`` flies it again. If the Core crashes
while the mission flies, the mission goes on with the edit. Once it has ended, a restart of the Core
drops the edit. To keep it, make the same change in ``first.yaml``, here ``latitude: 41.51509`` in the
first ``target``, and save:

.. literalinclude:: ../../../demo/operate.sh
   :language: sh
   :start-after: # docs: keep
   :end-before: # docs: end keep

Draw the flight
---------------

Once the mission has ended, so has the track. The demo's script draws it over the mission as it is saved now:

.. literalinclude:: ../../../demo/operate.sh
   :language: sh
   :start-after: # docs: plot
   :end-before: # docs: end plot

The picture is ``demo/out/flown.png`` in the clone. The script needs ``nav.position`` in the track, and draws
the depth if ``nav.depth`` is there too. If you are not user 1000 of your machine, put
``DEMO_UID=$(id -u)`` in front of ``docker``.

Fly an older revision
---------------------

An older revision is still there. Once the mission in the second terminal has ended, start the older one by
its name with the digits:

.. literalinclude:: ../../../demo/operate.sh
   :language: sh
   :start-after: # docs: older
   :end-before: # docs: end older

Stop it
-------

.. literalinclude:: ../../../demo/operate.sh
   :language: sh
   :start-after: # docs: stop
   :end-before: # docs: end stop

``state`` says what flies, and ``stop`` ends it. The fallback tree does not follow a stop. Nobody commands
the vehicle then, and what it does is up to its platform.

.. warning::

   This is no emergency stop: that is the platform's. If ``stop`` says that it is **not confirmed**, the
   robot may still be flying. Stop it at its platform.

Give a mission its values
-------------------------

A mission with an ``interface`` leaves values open, such as where to circle and for how long:
:doc:`subtrees` shows how to write one. Save this one, and see what it takes:

.. literalinclude:: ../../../demo/operate.sh
   :language: sh
   :start-after: # docs: inputs
   :end-before: # docs: end inputs

Each ``input`` line is a value to give. Start it with them:

.. literalinclude:: ../../../demo/operate.sh
   :language: sh
   :start-after: # docs: values
   :end-before: # docs: end values

- ``state`` prints what it was started with, and once it has succeeded, its outputs.
- An input left out, or given as ``input=~``, takes its default. If it has none and needs a value, or a value does not fit, the start
  is refused with the reason, and nothing flies.
- The values are of this start only. A change in flight keeps them.

See why a mission failed
------------------------

The Core always keeps the last minute before a mission fails. To see one, fly a mission whose guard asks
for more battery than there is:

.. literalinclude:: ../../../demo/operate.sh
   :language: sh
   :start-after: # docs: guarded
   :end-before: # docs: end guarded

``state`` soon says that it failed, that the fallback tree is flying, and which node of the mission failed:

.. code-block:: text

   the mission failed: node 2 (PlatformReady)

``poseidon fallback`` prints the fallback tree. To see what the ports of that node held, look back:

.. literalinclude:: ../../../demo/operate.sh
   :language: sh
   :start-after: # docs: failure
   :end-before: # docs: end failure

It prints every node that changed, with the seconds before the failure, and what its ports held at
that moment. The node that ``state`` names is at 0.0 s. A ``Sequence`` above it only passes the failure on:

.. code-block:: text

      0.0 s  node 2 PlatformReady failure
               reserve=1.0
               engaged=true  ($autopilot.engaged)
               battery=0.9999733332332222  ($engineering.battery)

- In brackets is the key that the port reads or writes, with its age where the value is not of that tick.
- A ``?`` stands for a key that had no value then. A node that needs one fails without it.
  It also stands for a key that the node writes too, as what it read is then not known.
- ``poseidon failure --ticks=20`` prints only the last 20 ticks, two seconds.
- A node that failed in the tick before too is not repeated. So under a ``Retry`` the condition stands where it
  first failed, and ``--ticks=1`` prints it at the end.

The record stays until the next mission fails or the Core ends. A stop is no failure. Poseidon C2 shows it
too, tick by tick on the tree: "Look back at the last failure".

When the Core is killed
-----------------------

Start ``first`` again. Then kill the Core, as a power cut would, and start it:

.. literalinclude:: ../../../demo/operate.sh
   :language: sh
   :start-after: # docs: kill
   :end-before: # docs: end kill

A Core that crashes by itself is started again by Docker, every time, until you stop it. Give it a few
seconds, and look:

.. literalinclude:: ../../../demo/operate.sh
   :language: sh
   :start-after: # docs: after
   :end-before: # docs: end after

``state`` says ``running``, and under it ``a restart of the Core interrupted mission 'first': it went on
where it was``. The line stays until you start a mission, and the log has it too. A leg that was done is not
flown again, and the leg it was on is flown to its end. Here that leg starts at home, because the simulated
vehicle is a part of the Core and begins there again.

A mission you changed with ``set`` goes on with the change, and ``state`` says ``edited since its save``. If
the Core could not write the change to its disk, the fallback tree flies instead, which tries to bring the
vehicle home, and ``state`` says why. After a mission with ``fallback: none`` nothing flies then, and the Core
stays idle. Where the mission does not go on, ``state`` also says if a ``start`` flies it with the change.

===========================================  ===================================================
After a restart                              You find
===========================================  ===================================================
Every revision you saved                     Kept
A change by ``set`` to the mission that      Kept, and the next ``start`` of that mission flies it too
was flying
A change by ``set`` to any other mission,    Gone, unless you saved it
also to one that had ended
The mission that flew                        Running, at the leg it was on. Idle if last seen
                                             flying over 5 minutes ago
Who held control                             Nobody. Take it again before you command
===========================================  ===================================================

After three restarts in a row that each interrupt the mission, the next one flies the fallback tree. After
three more that interrupt that, the Core stays idle until you start a mission. ``state`` says so. The
Core keeps that count on its disk. If the disk refuses it, ``state`` says so, and for the first
5 minutes the fallback tree flies instead of the mission. Repair the disk, and delete the file ``interrupted``
in the ``state`` folder. Otherwise the mission it names can go on, also if you had stopped it.

A mission that was last seen flying more than 5 minutes ago does not go on, and its fallback tree does not fly either. The
Core stays idle, and ``state`` says ``it was last seen flying over 47 min ago``. So a vehicle that lost power at sea waits
for you when you switch it on later on deck. ``start`` flies the mission from its beginning, with what you
changed by ``set``.

.. warning::

   Within those 5 minutes the vehicle goes on wherever it is, also on deck. Take the power off its
   propulsion or put the autopilot in manual. Then switch it on, and run ``poseidon stop`` before you give
   the propulsion back.

   After a power cut the Core needs a clock that ran on meanwhile. If the computer's clock has no battery,
   the vehicle stays idle, also at sea, and nothing brings it home: ``state`` says ``how long ago cannot be
   known``. Give the clock a battery, or have it set, as by GPS, before the Core starts.

   With ``restart: idle`` in the platform file, set before the vehicle goes to sea, it always waits for you
   on deck. It also waits at sea, after any crash in flight.

The tree first waits for the telemetry that it reads, 10 s at most, and ``state`` says for what.
``poseidon stop`` ends the wait and the flight.

When you are done, stop the Core. That ends a mission too, without the fallback tree. What you saved is
there the next time:

.. literalinclude:: ../../../demo/operate.sh
   :language: sh
   :start-after: # docs: down
   :end-before: # docs: end down

When it does not work
---------------------

=====================================  =================================================================
It says                                Do
=====================================  =================================================================
``The Core stays idle``                Read above it in the log what ended the Core before. Then start a
                                       mission
``last seen flying over ... ago``      Nothing flies by itself after 5 minutes. Start the mission again if
                                       you want it, from its beginning
``how long ago cannot be known``       The computer's clock stood still while it was off, or it was off for
                                       a few seconds only, or the record is damaged or from an older
                                       Core. Start the mission again. For the next time, give the clock
                                       a battery
``cannot write in the 'state' ...``    The disk is full, read-only or slow. See to it before you fly.
                                       ``poseidon state`` counts this as a fault
``cannot read first.yaml``             Hand the file over: ``save /dev/stdin < first.yaml``
``no Core answers at ...``             Start the Core. If it cannot start, Docker keeps trying, and its
                                       log says why
``no saved tree is 'first'``           Save it. ``poseidon trees`` lists what is there
``busy: another mission is running``   Stop that one first
``running with other arguments``       So is this one, with other values. Stop it first
``input 'center' is required``         Give the start a value for it: ``'center={north: 30}'``
``permission denied``                  You do not hold control. Take it with ``poseidon take``. If
                                       another operator holds it, that works only once they are silent
                                       for ten seconds. If your name is not listed as an operator, add
                                       it to ``deploy/config/authority.yaml`` with a ``number`` that
                                       nobody else has, and restart the Core. In a team, add the
                                       same line to every robot's file and restart each Core. A stop
                                       needs no control
``was edited since``                   This revision has changes by ``set``. Start it by the number that
                                       the message gives, or save its file again to drop them
``is flying with edits``               You saved the file that flies, without its changes. Save it again
                                       once the mission has ended
=====================================  =================================================================
