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

``demo/fault.yaml`` is the same ocean with a small battery. Fly the guarded square of :doc:`composites` in
it:

.. code-block:: sh

   MISSION=guide/guard.yaml PLATFORM=fault.yaml \
     docker compose -f demo/compose.yaml run --rm demo

On the third side the battery is down to the mission's reserve. The guard fails, so the mission fails, and
the fallback tree brings the vehicle home:

.. image:: fallback-track.png
   :width: 480
   :alt: The track: two sides of the square, the start of the third, and a straight line home

It prints ``mission failed`` and ``fallback succeeded``. The command itself fails, as the mission did.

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
   fail, and the fallback tree for the rest.

Write your own
--------------

1. Write it like a mission, as ``demo/my-fallback.yaml``.
2. Copy ``demo/fault.yaml`` to ``demo/my-platform.yaml``, and write ``fallback: my-fallback.yaml`` in it.
   The Core looks for it beside the platform file.
3. Fly a mission that fails, with ``PLATFORM=my-platform.yaml``.

- **It must not need what has just failed.** It asks ``PlatformReady`` without a ``reserve``: with the
  mission's own, it would fail at once.
- Keep it short and simple. It may use saved subtrees.
- Give it no ``role``: it is refused. A robot whose mission failed takes no part in a team.
- One that is refused stops the Core before the mission flies.

Next: :doc:`refusals`.
