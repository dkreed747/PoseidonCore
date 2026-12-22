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
2. Add ``kind: subtree``, and as ``tree`` the name that missions will use. It has letters, digits, ``_``
   and ``-``, and is not the name of a node.
3. For each value that should differ, add an input, and put its ``$name`` where the value was.

=====================================================  =============================================
An input                                               Is
=====================================================  =============================================
``seconds: float``                                     Required
``radius: { type: float, default: 10 }``               10 when a mission leaves it out
``depth: { type: optional<float> }``                   May be left out. The port inside is then left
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

A subtree can use other subtrees, but not itself. The Core puts each in its place before it flies, and
writes the mission as it was flown to ``demo/out/track.csv.yaml``.

Next: :doc:`fallback`.
