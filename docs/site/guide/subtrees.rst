A piece to use again
====================

A subtree is a file that other missions use as a node. This one is ``demo/trees/drift_for.yaml``:

.. literalinclude:: ../../../demo/trees/drift_for.yaml
   :language: yaml
   :caption: demo/trees/drift_for.yaml

A mission uses it by its name, twice here, with other values:

.. literalinclude:: ../../../demo/guide/areas.yaml
   :language: yaml
   :caption: demo/guide/areas.yaml

Fly it with ``MISSION=guide/areas.yaml``. ``LoiterFor``, beside it in ``demo/trees/``, circles for a time.

Write one
---------

1. Take a node that works out of your mission, with all below it. It becomes the ``root`` of a new file in
   ``demo/trees/``. The file's name is yours, but it ends in ``.yaml``.
2. As ``tree``, give it the name that missions will use. It has letters, digits, ``_`` and ``-``, and is not
   the name of a node.
3. For each value that should differ, add an input under ``interface``, and put its ``$name`` where the value
   was. Its name has at most 64 of the same characters, and may have a ``.``.

=====================================================  =============================================
An input                                               Is
=====================================================  =============================================
``seconds: float``                                     Required
``radius: { type: float, default: 10 }``               10 when a mission leaves it out
``level: { type: optional<marine.Level> }``            May be left out. The port inside is then left
                                                       out too: it takes its default, reads nothing
                                                       if it is optional, or is refused. Here it lets
                                                       a surface vehicle use the subtree
=====================================================  =============================================

To give an optional input nothing, whatever the default of the port inside, a mission writes ``~``:
:doc:`ports`.

The type is the one that the port inside has: :doc:`ports` has those of the keys, and
``poseidon nodes`` prints every port's. A ``description`` is for whoever uses it.

What ``$name`` means inside
---------------------------

================================  =====================================================================
Inside the subtree                Is
================================  =====================================================================
``$seconds``                      Its input, as this use has set it
``$nav.position``                 The platform's key, as in a mission
A key in its ``blackboard``       Its own, and another one in each use
Anything else                     Refused. A subtree does not see into the mission that uses it
================================  =====================================================================

An input takes a key as any port does. With ``center: $nav.position`` in the mission, ``$center`` is that
key inside, and is read again in every tick.

A ``role`` in a subtree says nothing to the mission that uses it: the role is that of the tree that was
started.

A subtree can use other subtrees, but not itself. A mission without an ``interface`` can be used in the same
way.

Start one by itself
-------------------

A start gives the inputs their values, so one file is a mission for any place. On a Core that is up:

.. code-block:: sh

   poseidon start LoiterFor 'center={north: 30}' 'level={depth: 3}' seconds=60

:doc:`operate` has the steps. A start gives values only, no ``$name``: a key would be read again in every
tick. The fallback tree has no values. There every input needs a ``default``, or an ``optional`` type.

The demo's Core flies one file without an operator, and takes the values after the platform file:

.. code-block:: sh

   mkdir -p demo/out
   docker compose -f demo/compose.yaml run --rm --entrypoint poseidon-core demo \
     trees/loiter_for.yaml out/track.csv platform.yaml 'center={north: 30}' 'level={depth: 3}' seconds=60

One value for several nodes: a fence
------------------------------------

An input is written once, and every node that names it reads the same value. Here it is the area that both legs
stay in:

.. literalinclude:: ../../../demo/guide/fence.yaml
   :language: yaml
   :caption: demo/guide/fence.yaml

Fly it with ``MISSION=guide/fence.yaml``. The first target is outside the area. At its edge the check fails, the
``Fallback`` goes on with the way back, and the mission goes on with the second leg.

- **It turns round once it is outside.** The turn takes it further by its speed divided by its ``yaw_rate``, which
  is 8.6 m here, and a current can add to that. So draw the area smaller than the water you have, or drive
  slower.
- **Leave out** ``memory: false`` **on the** ``Fallback``, as in :doc:`composites`: with it the vehicle would set
  out for the far target again as soon as it is back inside.
- A mission that begins outside its area takes the way back at once.
- A fence like this makes a mission smart. It does not keep the vehicle safe, for it holds only while the tree
  asks: a limit that must always hold is the platform's.
- **The mission has succeeded**, though the first target was never reached: the ``Fallback`` succeeds with the way
  back.

To fly it with another area:

.. code-block:: sh

   docker compose -f demo/compose.yaml run --rm --entrypoint poseidon-core demo \
     guide/fence.yaml out/track.csv platform.yaml 'area={center: {north: 0, east: 0}, radius: 20}'

What a mission gives
--------------------

A mission that succeeds can give values back. Name each under ``outputs``, and bind an output port of a node
or of a subtree to it. These are the lines of ``demo/tag.yaml`` (:doc:`ports` has all of it):

.. code-block:: yaml

   interface:
     outputs:
       tagged: { type: marine.Contact, description: "The vessel" }

.. code-block:: yaml

   - type: ChaseContact
     ports: { level: { depth: 5 }, speed: 2.5, tagged: $tagged }

The output is what was last written there when the mission succeeded. ``poseidon state`` and
``start --watch`` print it as ``ended with tagged=...``, a flight by itself as ``output tagged=...``. One that
no node wrote is left out, and a mission that fails gives none.

In flight
---------

A use is one node, which runs as long as the subtree does and ends as it does. A node inside goes by
both numbers: ``8/3`` is node 3 of the subtree that node 8 of the mission uses. The Core records
what was flown, with the nodes of each subtree below its use, in ``demo/out/track.csv.yaml``. That is for
reading: to fly again, fly your mission file.

Next: :doc:`fallback`.
