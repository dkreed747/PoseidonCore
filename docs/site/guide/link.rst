A link to other robots
======================

A ``Link`` carries bytes between robots: one for a radio, one for a sound modem. The Core decides what
is in a frame, and your link decides when it is sent. No mission, behavior or ``Io`` ever sees a link.

This one is a third plugin in the folder of :doc:`../first-plugin`. ``src/modem.cpp`` begins with these
lines:

.. literalinclude:: ../../../plugins/example/src/modem.cpp
   :language: cpp
   :end-before: // docs: device

A link needs a modem. This one is made up, and yours calls a driver. Paste it below:

.. literalinclude:: ../../../plugins/example/src/modem.cpp
   :language: cpp
   :start-after: // docs: device
   :end-before: // docs: end device

Then the link:

.. literalinclude:: ../../../plugins/example/src/modem.cpp
   :language: cpp
   :start-after: // docs: link
   :end-before: // docs: end link
   :append: }  // namespace

What it must promise
--------------------

===============================  ================================================================
When                             A ``Link``
===============================  ================================================================
It is made                       Throws for a setting it cannot use, which stops the Core with your
                                 words. It throws for nothing else and does not wait for its modem:
                                 the Core flies nothing until the constructor is done
Its modem is absent or fails     Takes that as hearing nobody, and tries again from its own thread. No
                                 exception may leave that thread: it would end the Core
It may speak                     Calls ``next_frame`` then and not before, and sends what it gets
                                 whole. A modem that takes turns asks at the start of its turn. One
                                 without turns asks at a steady pace, such as twice a second
It is given no bytes             Sends nothing at all, goes on hearing, and asks again at its next
                                 turn. The robot is silent, or its Core has not begun to fly
A frame came in                  Calls ``hear`` with the bytes as they were sent, without what a modem
                                 fills a frame up with. It drops a damaged one. Late or twice does no
                                 harm
It hears nobody                  Goes on. A robot out of reach is normal
The Core asks for its capacity   Says what it does now, from any thread. The Core picks the way by it,
                                 so a link that promises too much gets commands that come too late.
                                 It need not say how much is lost: the Core counts. ``turn_s``
                                 holds for every robot on the medium, also for those that speak
                                 less often than this one: who is silent for three of them is lost.
                                 A fixed ``air_s`` is fine. A link that measures it says, while it
                                 calls ``hear``, what that frame took, not an average: the age of its
                                 values is reckoned with it
The Core ends                    Ends its threads in its destructor
===============================  ================================================================

A link carries from 32 to 65536 bytes in a frame.

Register it
-----------

At the end of ``src/modem.cpp``:

.. literalinclude:: ../../../plugins/example/src/modem.cpp
   :language: cpp
   :start-after: // docs: register
   :end-before: // docs: end register

At the end of ``CMakeLists.txt``:

.. literalinclude:: ../../../plugins/example/CMakeLists.txt
   :language: cmake
   :start-after: # docs: modem
   :end-before: # docs: end modem

Test it
-------

``tests/modem_test.cpp``:

.. literalinclude:: ../../../plugins/example/tests/modem_test.cpp
   :language: cpp

Use it
------

The platform file names each link of the robot, and says what kind it is. The rest is for your
constructor. Every robot has a ``number`` of its own, by which the others know it,
and a ``state`` folder, made beforehand, where it counts its starts:

.. code-block:: yaml

   core: { id: 7c3e1a52-4b8d-4f0e-9a61-d2f5c8b7e394, name: scout, number: 2, state: state }
   links:
     rf: { type: modem, every: 0.5 }
     sound: { type: modem, every: 10 }

If the platform file names an ``authority`` file, each operator and supervisor in it needs a ``number`` too,
the same in every robot's file. By it the other robots see who holds control of this one:
``{ name: station-1, role: operator, number: 1 }``.

A Core that serves the API opens them, and says whom it hears:

.. code-block:: text

   link rf: hears robot 3
   robot 3 is reached directly

The second line means that robot 3 hears this one too, on this link or on another. ``robot 4 is reached
through robot 3`` names a robot whose best way is through another. ``robot 3 has started again`` says that its
Core did. The last values it sent before stay, with their age, until new ones come.

This page's modem reaches only its own process, so with it a Core hears nobody. With yours, more lines
may come. Each begins with the name of the link. The last four come once,
and the one that names a version once for each version:

.. list-table::
   :header-rows: 1

   * - The Core says
     - What it means, and what to change
   * - ``no longer hears robot 3``
     - Three of your ``turn_s`` passed in silence, more where frames are lost, and at least 3 s. That is
       normal for a robot out of reach. If it comes and goes all the time, ``turn_s`` is shorter than that robot's turns
   * - ``got 64 bytes that are no frame of this version``
     - Your link changes frames on the way, or adds to them
   * - ``got 64 bytes that are noise, or a frame of version 4``
     - The other robot has another release of Poseidon: give both the same. Or your link changes the first byte of
       a frame
   * - ``hears itself, or another robot with its number 2``
     - Your link hands in the frames it sent: drop them. Or two platform files have one ``number``
   * - ``robot 3 sends far more frames than the link has turns, so some are dropped``
     - ``turn_s`` is longer than the real turns: say the real ones. Or that robot sends without a pause

A headless flight leaves them closed, with ``real_time`` too: only a Core that serves the API is part of
a team.

To try two robots on one machine use the link ``sim``, and on a network the link ``zenoh``. Both are in
``docs/platform.md`` in the repository.

Reference: :doc:`../forge/link`.
