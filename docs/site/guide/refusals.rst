Read a refusal
==============

The Core checks the whole mission before it flies, and lists what is wrong. It looks in three steps, and
stops after the first that finds something: how the file is written, its subtrees, its nodes. So a file
that you have put right can be refused again, for something else.

How it is written
-----------------

.. literalinclude:: ../../../demo/guide/unread.yaml
   :language: yaml
   :caption: demo/guide/unread.yaml
   :linenos:

``MISSION=guide/unread.yaml`` answers:

.. literalinclude:: ../../../demo/guide/unread.txt
   :language: none

Each line of the answer begins with the line of the file. Here it is ``ports`` with an ``s``, a
key that must be a whole port, and a node that does not say what it is.

What the nodes take
-------------------

.. literalinclude:: ../../../demo/guide/refused.yaml
   :language: yaml
   :caption: demo/guide/refused.yaml

``MISSION=guide/refused.yaml`` answers:

.. literalinclude:: ../../../demo/guide/refused.txt
   :language: none

======================================  ============================================================
It says                                 Do
======================================  ============================================================
``unknown node type``                   Check the spelling, capitals too. A subtree goes by the name in its
                                        ``tree`` line, not by its file's, and the file ends in ``.yaml``.
                                        After ``There is`` are types with a longer name: ``MoveToWaypoint`` is
                                        now ``LocalMoveToWaypoint``, or ``GlobalMoveToWaypoint``
``no port``, ``is required``            One mistake often gives both: here ``levl`` for ``level``.
                                        ``only`` lists the ports that a mission gives, and counts
                                        those that use a key by themselves: see :doc:`ports`. Older
                                        missions have ``depth: 5``, which is now ``level: { depth: 5 }``. In a
                                        subtree, an input of its own for the depth becomes a
                                        ``marine.Level``, passed on as ``level: $level``: a number cannot be
                                        put into ``{ depth: $down }``
``a 'depth' or an 'altitude'``          A ``level`` is one of the two, not both and not neither. With
                                        ``poseidon set``, take the old one away: ``'level={altitude: 5,
                                        depth: ~}'``
``field 'longitude' is required``       A place in degrees has both, ``latitude`` and ``longitude``
``heading``, ``turn_rate``              Were in degrees. They are now ``yaw``, or ``vehicle_yaw`` for a
                                        port, and ``yaw_rate``, in radians: multiply by 0.017453. A plugin
                                        reads ``nav.yaw`` for ``nav.heading``
``in radians``                          The number is in degrees: multiply by 0.017453
``not the float wanted``                Write a number, without a unit, or a key, with its ``$``
``which nothing declares``              Check the key's name in :doc:`ports`. The Core also says this when
                                        the platform has no such key
``but key ... is a``                    The port and the key have other types: take another key
``wrong number of children``            A decorator has one child, a ``Sequence`` at least one, a behavior
                                        none
======================================  ============================================================

A node goes by its ``id``, which a file from ``poseidon get`` has. Without one it gets the next number above the
largest in the file, from the top: in a file without any ``id`` the root is node 1. Node ``8/3`` is node 3 in the
file of the subtree that node 8 uses.

Others you may meet
-------------------

==============================================  ====================================================
It says                                         Do
==============================================  ====================================================
``yaml-cpp: error at line 7, column 6``         Look there, and one line above: indent with spaces, never
                                                tabs, and line up what belongs together
``tree refused: ...``, above all else           A file in ``demo/trees/`` is not read, for the reason
                                                given. A mission that uses it is then refused too
``a second 'Leg'``                              Two files in ``demo/trees/`` have this ``tree`` name. The line
                                                names the one that counts, so a mission may be refused
                                                for ports that you did not write
``which subtree Leg does not have``             A ``$name`` inside the subtree is not one of its inputs
==============================================  ====================================================

It flew, and failed
-------------------

A line that begins with ``fault at`` says why a node failed. A behavior can also warn in this way, and fly
on:

==============================================  ====================================================
It says                                         Do
==============================================  ====================================================
``input port 'position' has no value``          The platform does not report the key: :doc:`ports`. For the
                                                ``position`` of a ``Global`` node, the platform file has no
                                                ``geo_origin``
``heard no 'nav.geo_position' from a robot``    No robot in reach has the role, or it does not share the
                                                key. The Core's log says who was heard, and with which role
``cannot command key 'autopilot.yaw'``          Two nodes give one command at once, and the line names
                                                both: see ``Parallel`` in :doc:`composites`
``the mission ran past its time limit``         It took longer than the platform file's ``max_seconds``.
                                                Often a ``Drift`` or ``Loiter`` has no ``Timeout``, steps
                                                are right under ``memory: false`` and begin again, or a
                                                target is too far
``a radius of 5 m is too tight``                Give ``Loiter`` at least the ``radius`` that the line
                                                says the vehicle needs
``a depth of 60 m is too deep``                 The line says how deep this vehicle goes: give the
                                                behavior a ``depth`` of no more. In the simulator it is the
                                                setting ``max_depth``, 100 if left out
``an altitude needs 'nav.altitude'``            The seabed is out of the sensor's range, or the platform
                                                does not measure it. Give a ``depth``, or in the simulator a
                                                ``seabed``
``an altitude of 5 m is too low here``          The seabed is deeper than this vehicle can follow: give a
                                                larger ``altitude``, or a ``depth``
``a yaw at the target needs a vehicle``         This vehicle must move to turn. Leave the ``yaw`` out
``the vehicle leaves the target``               A warning. It coasts, or a current carries it, before it has
                                                turned to its ``yaw``, and it drives back. Give
                                                ``MoveToWaypoint`` a wider ``radius`` or less ``speed``,
                                                and a ``Timeout``
``the water is shallower than an altitude``     A warning. The vehicle drives at the surface, and that counts
                                                as there. Give a smaller ``altitude``
``a speed of 5 m/s is too fast``                A warning. The vehicle drives at its top speed, which the
                                                line says
``the vehicle cannot turn tight enough``        A warning. Give ``Loiter`` a larger ``radius``
``the current is too strong``                   A warning. Give the behavior more ``speed``, up to the
                                                top speed of the vehicle: no more than that helps
==============================================  ====================================================

Without a fault, a node has just said no: a check that did not hold, or a ``Timeout``. The last line of
the mission names it, as in ``mission failed after 85.8 s: node 11 (Timeout)``. The node has the same
number in ``demo/out/track.csv.yaml``. If several failed at once it is the lowest: the last child that
failed, and in it the last child that failed. To see what the vehicle was doing, find that time in
``demo/out/track.csv``.
