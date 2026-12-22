A link to other robots
======================

A ``Link`` carries bytes between robots: one for a radio, one for a sound modem. The Core decides what
is in a frame, and your link decides when it is sent. No mission, behavior or ``Io`` ever sees a link.

.. literalinclude:: ../../../plugins/example/src/modem.cpp
   :language: cpp
   :start-after: // docs: link
   :end-before: // docs: end link

It needs a modem. This one is made up. Yours calls a driver:

.. literalinclude:: ../../../plugins/example/src/modem.cpp
   :language: cpp
   :start-after: // docs: device
   :end-before: // docs: end device

What it must promise
--------------------

===============================  ================================================================
When                             A ``Link``
===============================  ================================================================
It is made                       Refuses a setting it cannot use. A throw stops the Core with your
                                 words. It asks for no frame before its constructor is done
It may speak                     Calls ``next_frame`` then and not before, and sends what it gets
                                 whole. A modem that takes turns asks at the start of its turn. One
                                 without turns asks at a steady pace, such as twice a second
A frame came in                  Calls ``hear`` with the bytes as they were sent. It drops a damaged
                                 one
It hears nobody                  Goes on. A robot out of reach is normal
The Core asks for its capacity   Says what it does now, from any thread. The Core picks the way by it,
                                 so a link that promises too much gets commands that come too late.
                                 It need not say how much is lost: the Core counts
The Core ends                    Ends its threads in its destructor
===============================  ================================================================

A link carries from 32 to 65536 bytes in a frame.

Register it
-----------

.. literalinclude:: ../../../plugins/example/src/modem.cpp
   :language: cpp
   :start-after: // docs: register
   :end-before: // docs: end register

In ``CMakeLists.txt``:

.. literalinclude:: ../../../plugins/example/CMakeLists.txt
   :language: cmake
   :start-after: # docs: modem
   :end-before: # docs: end modem

Test it
-------

.. literalinclude:: ../../../plugins/example/tests/modem_test.cpp
   :language: cpp
   :start-after: // docs: test
   :end-before: // docs: end test

Use it
------

The platform file names each link of the robot, and says what kind it is. The rest is for your
constructor. Every robot has a ``number`` of its own, by which the others know it:

.. code-block:: yaml

   core: { id: 7c3e1a52-4b8d-4f0e-9a61-d2f5c8b7e394, name: scout, number: 2 }
   links:
     rf: { type: modem, every: 0.5 }
     sound: { type: modem, every: 10 }

A served Core opens them, and says whom it hears:

.. code-block:: text

   link rf: hears robot 3

A headless flight leaves them closed, since it does not run in real time.

Reference: :doc:`../forge/link`.
