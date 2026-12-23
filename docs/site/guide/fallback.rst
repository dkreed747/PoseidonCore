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

It prints ``mission failed`` and ``fallback succeeded``. The command itself fails, as the mission did.

=============================================  =====================================================
The mission                                    Then
=============================================  =====================================================
Fails                                          The fallback tree flies
Runs for longer than ``max_seconds``           It is stopped, and the fallback tree flies
Succeeds, or an operator stops it              It does not
=============================================  =====================================================

Nothing follows the fallback tree, whether it succeeds or fails.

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
- While it flies, the robot has the ``role`` that this tree gives, or none, and not the failed mission's.
- One that is refused stops the Core before the mission flies.

Next: :doc:`refusals`.
