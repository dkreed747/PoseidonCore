When the mission fails
======================

The fallback tree is a second mission that the Core flies when the first one has failed. This one is
``demo/fallback.yaml``:

.. literalinclude:: ../../../demo/fallback.yaml
   :language: yaml
   :caption: demo/fallback.yaml

The platform file names it. Every flight of this guide had it ready, from ``demo/platform.yaml``:

.. literalinclude:: ../../../demo/platform.yaml
   :language: yaml
   :caption: demo/platform.yaml

See it fly
----------

The mission ``home.yaml`` of :doc:`composites` has a plan for a low battery. It has none for a fouled
propeller. ``demo/slow.yaml`` is the same ocean with a vehicle that makes 0.6 m/s at most, where the mission
asks for 1.5, and with a time limit of three minutes:

.. literalinclude:: ../../../demo/slow.yaml
   :language: yaml
   :caption: demo/slow.yaml

.. code-block:: sh

   MISSION=guide/home.yaml PLATFORM=slow.yaml \
     docker compose -f demo/compose.yaml run --rm demo

On the third side the time is up. The Core stops the mission, which has failed, and the fallback tree brings
the vehicle home:

.. image:: fallback-track.png
   :width: 480
   :alt: The track: two sides of the square, most of the third, and a straight line home

It prints ``mission failed after``, the time and why, ``the mission ran past its time limit``, and then
``fallback succeeded``. The command itself fails, as the mission did.

=============================================  =====================================================
The mission                                    Then
=============================================  =====================================================
Fails                                          The fallback tree flies
Runs for longer than ``max_seconds``           It is stopped, and the fallback tree flies
Does either, and says ``fallback: none``       Nothing flies
Succeeds, or an operator stops it              Nothing flies
=============================================  =====================================================

Nothing follows the fallback tree, whether it succeeds or fails.

Fly without one
---------------

The fallback tree is for what nobody planned for. What you can plan for goes in the mission. A mission for
which that one tree is wrong says ``fallback: none``, beside ``tree``. This one is a one-way trip to a boat
200 m north. If it fails, the crew picks the vehicle up where it comes up, and a tree that drives it home
would take it away from them:

.. literalinclude:: ../../../demo/guide/alone.yaml
   :language: yaml
   :caption: demo/guide/alone.yaml

.. code-block:: sh

   MISSION=guide/alone.yaml PLATFORM=fault.yaml \
     docker compose -f demo/compose.yaml run --rm demo

The battery is down to its reserve on the way. It prints ``mission failed``, and no fallback after it. The
flight and its track end there, so you do not see the rest: nobody commands the vehicle, and nothing brings
it home.

- **The simulated vehicle** stops, comes up and drifts with the current.
- **Yours does what its platform's document says.** Read that before you write the line. :doc:`io` has what
  every platform must promise.
- ``none`` is all that ``fallback`` can say in a mission. Which tree flies is for the platform file to say.
- The mission that you start decides. The line in a mission that it uses as a node does not count.
- A platform file that has no ``fallback`` line gives none of its missions a fallback tree.

.. note::

   A ``Fallback`` node is something else: a choice inside one mission. Use it for what you expect to
   fail, such as a battery that runs low, and the fallback tree for the rest.

Write your own
--------------

1. Write it like a mission, as ``demo/my-fallback.yaml``.
2. Copy ``demo/slow.yaml`` to ``demo/my-platform.yaml``, and write ``fallback: my-fallback.yaml`` in it.
   The Core looks for it beside the platform file.
3. Fly ``MISSION=guide/home.yaml PLATFORM=my-platform.yaml``. The mission fails after three minutes, and your
   tree flies.

- **It must not need what has just failed.** This one asks ``PlatformReady`` without a ``reserve``, so it comes
  home on a low battery too.
- Keep it short and simple. It may use saved subtrees.
- Give it no ``role``: it is refused. A robot whose mission failed takes no part in a team.
- One that is refused stops the Core before the mission flies.
- On a Core that serves, ``poseidon fallback`` prints the one it has loaded.

Next: :doc:`refusals`.
