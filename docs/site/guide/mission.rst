A first mission
===============

A mission is one file. This one drives to two places, three metres down:

.. literalinclude:: ../../../demo/guide/first.yaml
   :language: yaml
   :caption: demo/guide/first.yaml

- ``poseidon: 1`` is the version of the file format, and ``tree`` the mission's name.
- ``root`` is the one node at the top. A node has a ``type``, its ``ports``, which are what it is told,
  and its ``children``.
- A ``Sequence`` runs its children in order. ``GlobalMoveToWaypoint`` drives, and is done when it is there.
- ``target`` is a place as on a chart, in degrees. South and west are negative.
- ``level`` is how deep, in metres: ``{ depth: 3 }``. :doc:`ports` has the other way, a height above the seabed.

A place can also be in metres north and east of where the platform counts from, which in the simulator is
where the vehicle starts. ``LocalMoveToWaypoint`` takes that: ``target: { north: 40, east: 20 }`` is the
first of these two. The rest of this guide does so, as its missions stay near the start.

Fly it
------

.. include:: /clone.inc

In the clone's root, make the demo's image, which is the Core's plus what draws a track:

.. code-block:: sh

   export DEMO_UID=$(id -u)  # so that the results are yours. Set it again in a new terminal
   CORE=poseidon-core docker compose -f demo/compose.yaml build

Every mission of this guide is in ``demo/guide/``. Fly the first one, in a simulator, as fast as the
machine can:

.. code-block:: sh

   MISSION=guide/first.yaml docker compose -f demo/compose.yaml run --rm demo

It prints ``mission succeeded``, and draws the track in ``demo/out/track.png``. A ``+`` is a place that
the mission names, or the fallback tree, which tries to bring the vehicle home when a mission fails:

.. image:: first-track.png
   :width: 480
   :alt: The track of the first mission: north to the first point, round, and south to the second

Fly your own
------------

Copy a mission, change a number in it, and fly it. The images stay as they are: only a new version of the
Core needs new ones.

.. code-block:: sh

   cp demo/guide/first.yaml demo/mine.yaml
   MISSION=mine.yaml docker compose -f demo/compose.yaml run --rm demo

==============================  ====================================================================
In front of the command         Says
==============================  ====================================================================
``MISSION=mine.yaml``           Which mission, from ``demo/``
``PLATFORM=fault.yaml``         Which platform file, from ``demo/``: the simulator's ocean and battery,
                                and the fallback tree. Left out, it is ``platform.yaml``
==============================  ====================================================================

A mission for a robot in a team can also say what that robot is to the others: ``role: scout``, beside
``tree``. ``poseidon state`` prints it.

For a vehicle on the surface, leave every ``level`` out of the mission, and fly it with the platform
file of such a vehicle. Its ``core: { plugins: surface }`` picks the behaviors that know no depth:

.. code-block:: sh

   MISSION=surface.yaml PLATFORM=surface-platform.yaml \
     docker compose -f demo/compose.yaml run --rm demo

Next: :doc:`ports`.
