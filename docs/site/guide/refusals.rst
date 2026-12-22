Read a refusal
==============

The Core checks the whole mission before it flies, and lists what is wrong. It looks in three steps, and
stops after the first that finds something: how the file is written, its subtrees, its nodes. So a file
that you have put right can be refused again, for something else.

How it is written
-----------------

.. literalinclude:: ../../../demo/guide/unread.yaml
   :language: yaml
   :linenos:

``MISSION=guide/unread.yaml`` answers:

.. literalinclude:: ../../../demo/guide/unread.txt
   :language: none

Nodes are counted from the top of the file, and the root is node 0. Here it is ``ports`` with an ``s``, a
key that must be a whole port, and a node that does not say what it is.

What the nodes take
-------------------

.. literalinclude:: ../../../demo/guide/refused.yaml
   :language: yaml

``MISSION=guide/refused.yaml`` answers:

.. literalinclude:: ../../../demo/guide/refused.txt
   :language: none

======================================  ============================================================
It says                                 Do
======================================  ============================================================
``unknown node type``                   Check the spelling, capitals too. For a subtree, see below
``no port``, ``is required``            One mistake often gives both: here ``dept`` for ``depth``
``not the float wanted``                Write a number, without a unit
``which nothing declares``              Check the key's name in :doc:`ports`. The Core also says this when
                                        the platform has no such key
``but key ... is a``                    The port and the key have other types: take another key
``wrong number of children``            A decorator has one child, a ``Sequence`` at least one, a behavior
                                        none
======================================  ============================================================

In these, a subtree counts as the nodes that it stands for. When a number does not lead you to the node,
the type does.

Others you may meet
-------------------

==============================================  ====================================================
It says                                         Do
==============================================  ====================================================
``yaml-cpp: error at line 7, column 6``         Look there, and one line above: indent with spaces, never
                                                tabs, and line up what belongs together
``tree refused: ...``, above all else           A file in ``demo/trees/`` is not read, for the reason
                                                given. A mission that uses it then has an
                                                ``unknown node type``
``is a saved mission, not a subtree``           Its file needs ``kind: subtree``
``which subtree Leg does not have``             A ``$name`` inside the subtree is not one of its inputs
==============================================  ====================================================

It flew, and failed
-------------------

A line that begins with ``fault at`` says why a node failed:

==============================================  ====================================================
It says                                         Do
==============================================  ====================================================
``input port 'depth' has no value``             The platform does not report the key: :doc:`ports`
``was written twice in one tick``               Two nodes give one command: see ``Parallel`` in
                                                :doc:`composites`
``a circle of 5 m is too tight``                Give ``Loiter`` a larger ``radius``
==============================================  ====================================================

Without a fault, a node has just said no: a check that did not hold, or a ``Timeout``. The last row of
``demo/out/track.csv`` before the fallback tree took over has the behavior that ran then.
