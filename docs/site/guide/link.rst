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
A frame came in                  Calls ``hear`` with the bytes as they were sent, without what a modem
                                 fills a frame up with. It drops a damaged one. Late or twice does no
                                 harm
It hears nobody                  Goes on. A robot out of reach is normal
The Core asks for its capacity   Says what it does now, from any thread. The Core picks the way by it,
                                 so a link that promises too much gets commands that come too late.
                                 It need not say how much is lost: the Core counts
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
constructor. Every robot has a ``number`` of its own, by which the others know it:

.. code-block:: yaml

   core: { id: 7c3e1a52-4b8d-4f0e-9a61-d2f5c8b7e394, name: scout, number: 2 }
   links:
     rf: { type: modem, every: 0.5 }
     sound: { type: modem, every: 10 }

A Core that serves the API opens them, and says whom it hears:

.. code-block:: text

   link rf: hears robot 3

This page's modem reaches only its own process, so with it a Core hears nobody. With yours, ``link
rf: no longer hears robot 3`` comes after three silent turns, and at least 3 s. Three more lines may come,
each once: ``got 64 bytes that are no frame of this version``, for a link that changes frames on the way,
``hears itself, or another robot with its number 2``, and ``robot 3 sends far more frames than the link
has turns, so some are dropped``, where ``turn_s`` is longer than the link's real turns.

A headless flight leaves them closed, with ``real_time`` too: only a Core that serves the API is part of
a team.

To try two robots on one machine, use the link ``sim``, in ``docs/platform.md`` in the repository.

Reference: :doc:`../forge/link`.
