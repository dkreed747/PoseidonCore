Nodes, ports and keys
=====================

A port takes a value, or a key whose value changes as the vehicle moves:

.. literalinclude:: ../../../demo/guide/keys.yaml
   :language: yaml
   :caption: demo/guide/keys.yaml

Fly it with ``MISSION=guide/keys.yaml``.

==========================  ========================================================================
A port is given             It reads
==========================  ========================================================================
``speed: 1``                The value
``target: $nav.position``   The key, **again in every tick**, ten times a second. So this target moves
                            with the vehicle
``$peer.<role>.<key>``      The key of another robot, as in ``$peer.scout.nav.geo_position``: the newest
                            from those whose mission says ``role: scout``. It reads nothing once that is
                            older than the key's max age for other robots, which is 60 s for this one. The
                            plugin that has the key says if it is shared, and how long it is good for
``$team.peers``             Every other robot of the team, for a plugin that takes the list: :doc:`team`
Nothing: it is left out     Its default. A port without one is required, and the Core says so before it
                            flies, but for an optional port, which then reads nothing
``speed: ~``                Nothing, even where the port has a default. In a mission file, a port that
                            needs a value is then refused, and an output is discarded
==========================  ========================================================================

How a value is written
----------------------

================  ==============================================  =================================
Type              Written                                         Note
================  ==============================================  =================================
A number          ``5``, ``1.5``                                  No unit: ``5m`` is refused
A bool            ``true``, ``false``                             Not ``yes`` or ``on``
A struct          ``{ latitude: 41.515, longitude: -71.345 }``    A field left out takes its default,
                  ``{ north: 40, east: 20 }``                     which is 0 for metres. A latitude and a
                                                                  longitude have none: write both
A list            ``[1, 2.5]``
A duration        ``90s``, ``1500ms``, ``2h``                     Only where a port's type is
                                                                  ``duration``. ``seconds`` is a number
A string          ``survey``, ``"5"``                             Quote one that reads as a number. One
                                                                  that starts with ``$`` is written
                                                                  ``$$``
================  ==============================================  =================================

A ``$key`` is a whole port, never a field in one: ``{ north: $nav.depth }`` is refused.

Units are the same everywhere: metres, m/s, seconds, and radians clockwise from true north, so east is
1.571, south 3.142 and west 4.712: degrees times 0.017453. Latitude and longitude are degrees, negative
to the south and west. North and east are counted from the platform's origin, which is where the
simulator starts. Depth is positive down. A share, such as the battery's, is from 0 to 1.

The nodes that come with the Core
---------------------------------

========================  ====================================  ============================================
Type                      Ports, with their defaults            Does
========================  ====================================  ============================================
``GlobalMoveToWaypoint``  ``target``, ``level``, ``speed`` 1,   Drives there. Succeeds within ``radius``
                          ``radius`` 2, ``yaw``                 and, given a ``yaw``, facing that way
``LocalMoveToWaypoint``   The same                              The same, with ``target`` in metres
``GlobalDrift``           ``center``, ``radius``, ``level``,    Drifts in the area, and drives back when the
                          ``speed`` 1                           current has carried it out. Never ends
``LocalDrift``            The same                              The same, with ``center`` in metres
``GlobalLoiter``          ``center``, ``level``, ``radius``     Circles the point. Never ends
                          10, ``speed`` 0.5, ``clockwise``
                          true
``LocalLoiter``           The same                              The same, with ``center`` in metres
``RunPayload``            ``within`` 5                          Holds the payload on. Never ends. Fails if
                                                                that is off for ``within`` seconds
``TagContact``            ``contact``                           Succeeds once the vehicle has been within
                          ``$detector.contact``,                ``distance`` of a contact for ``seconds``.
                          ``distance`` 10, ``seconds`` 3,       Fails when the last report is older than
                          ``oldest`` 60                         ``oldest``. Gives ``place``, where to drive,
                                                                and ``tagged``, the contact: see
                                                                `Going after a contact`_
``StaySilent``            ``at_most``                           Sends nothing to the team, for so many
                                                                seconds at most. Never ends: see :doc:`team`
``PlatformReady``         ``reserve`` 0                         Fails when the platform has taken control,
                                                                or no more than ``reserve`` of the battery is
                                                                left
``BatteryAboveReserve``   ``reserve``                           Fails when no more than ``reserve`` of the
                                                                battery is left, whoever is in control
``InsideDepthBand``       ``band``                              Fails when the vehicle is shallower or
                                                                deeper than ``band`` allows. Not on a
                                                                surface vehicle
``GlobalInsideArea``      ``area``                              Fails when the vehicle is outside the area
``GlobalOutsideArea``     ``area``                              Fails when the vehicle is inside the area
``LocalInsideArea``       ``area``                              As ``GlobalInsideArea``, with the ``center`` in
                                                                metres
``LocalOutsideArea``      ``area``                              As ``GlobalOutsideArea``, with the ``center`` in
                                                                metres
``ContactReported``       ``contact``                           Fails while nobody reports a contact. Put it
                          ``$detector.contact``                 in a ``Retry`` to wait for one
========================  ====================================  ============================================

From ``PlatformReady`` on they are checks. But for ``ContactReported``, put one first in a ``Sequence`` with
``memory: false``, or it is asked only once: :doc:`composites` has examples. They fail too when nobody reports what they check. That page
also has the guards, which ask about any key that is a ``bool`` or a ``float``.

A band is ``{ shallowest: 2, deepest: 20 }``, or has only one end. The surface is outside a band with a
``shallowest``. So dive before the ``Sequence`` that has the check, to at least 1 m below ``shallowest``,
and come up after it. Each ``MoveToWaypoint`` is done within 1 m of its ``level``.

An area is a circle: ``{ center: { latitude: 41.515, longitude: -71.345 }, radius: 100 }``, or with a ``center``
of ``{ north: 0, east: 0 }`` for a ``Local`` check. The radius is in metres, and neither may be left out.
:doc:`subtrees` has a mission that turns round at the edge of one. To keep out of an area take an
``OutsideArea`` check, not an ``Inverter`` over an ``InsideArea``: that would hold when nobody reports where the
vehicle is.

A ``Global`` node takes a place as latitude and longitude, and a ``Local`` one as metres north and east. A
``Global`` one needs a platform that knows where on the Earth it is. The simulator does when its platform
file has a ``geo_origin``.

A ``level`` is ``{ depth: 5 }``, metres down from the surface, or ``{ altitude: 5 }``, metres up from the
seabed. It is one of the two, and only a surface vehicle leaves it out. At an altitude the vehicle follows the
seabed below it. The leg fails where the platform cannot tell how far that is, and in water shallower than the
altitude the vehicle drives at the surface, and warns. At the surface the seabed can be out of the sensor's
range, and an altitude then fails at once: dive with a leg at a ``depth`` first. The simulator has a seabed
when its platform file has a ``seabed``. The one of this guide is 30 m down, so this mission dives to 10 m,
and then to 25 m:

.. literalinclude:: ../../../demo/guide/altitude.yaml
   :language: yaml
   :caption: demo/guide/altitude.yaml

A ``yaw`` is the way the vehicle faces when it is there, and may be left out. It stops and turns, which takes
a vehicle that can turn on the spot. A current carries it meanwhile, and it drives back when it has left the
``radius``. So in a current give it a wider one. This leg ends facing east:

.. code-block:: yaml

   type: LocalMoveToWaypoint
   ports: { target: { north: 40, east: 20 }, level: { depth: 3 }, radius: 5, yaw: 1.571 }

To hold a place under water with a torpedo, take a ``Loiter``. Under a ``Drift`` it floats up when it stops, and
dives again.

Going after a contact
---------------------

``TagContact`` does not drive. It writes where the contact is now to a key of the mission, and a
``GlobalMoveToWaypoint`` beside it drives there. The two are a subtree, ``ChaseContact``:

.. literalinclude:: ../../../demo/trees/chase_contact.yaml
   :language: yaml
   :caption: demo/trees/chase_contact.yaml

This mission searches, tags a vessel with it and comes home:

.. literalinclude:: ../../../demo/tag.yaml
   :language: yaml
   :caption: demo/tag.yaml

Fly it with ``MISSION=tag.yaml PLATFORM=tag-platform.yaml``. At its end it prints the vessel, its output
``tagged``: :doc:`subtrees`.

- ``TagContact`` keeps the last report and moves it on, so a gap in the reports does not end the chase. A
  ``ContactReported`` in front of it, asked in every tick, would.
- A chase may never end: this torpedo cannot stay within 2 m of the vessel for 3 s, and a vessel may be faster. So
  put a ``Timeout`` around it, as here.
- With ``seconds`` well above 3, give an underwater vehicle a small ``radius``, such as 0.3. Within it the drive
  commands nothing, and the vehicle loses its depth.
- To stay with the vessel's last place afterwards, put a ``GlobalLoiter`` with the ``center: $target_now`` behind the
  ``Parallel``: the key is the subtree's own.
- What a subtree is, and where its file goes: :doc:`subtrees`.

Every node with its ports
-------------------------

The nodes that decide what runs are on the next page. To list every node with all its ports, your
plugins' too, ask a Core that is served:

.. code-block:: sh

   docker compose -f deploy/compose.yaml up --detach poseidon-core
   docker compose -f deploy/compose.yaml run --rm poseidon nodes
   docker compose -f deploy/compose.yaml down

It prints no defaults. A port that you leave out and that has none is refused, by name, before the
mission flies. Most of a behavior's other ports read a key of the platform by themselves.

The keys of the platform
------------------------

==========================  ==========================  ===============================================
Key                         Type                        Is
==========================  ==========================  ===============================================
``platform.spec``           ``marine.PlatformSpec``     What the vehicle is and can do: its speeds, how
                                                        fast it turns, how deep it goes
``nav.position``            ``marine.LocalPosition2D``  Where the vehicle is, ``north`` and ``east``
``nav.geo_position``        ``marine.GeoPosition2D``    The same place, ``latitude`` and ``longitude``
``nav.depth``               ``float``                   How deep. Not on a surface vehicle
``nav.altitude``            ``float``                   How high above the seabed, where the platform can
                                                        tell. Not on a surface vehicle
``nav.yaw``                 ``float``                   Where it points, radians from true north
``nav.speed``               ``float``                   Over the ground
``engineering.battery``     ``float``                   What is left of it, 0 to 1
``autopilot.engaged``       ``bool``                    It follows the mission's commands
``payload.active``          ``bool``                    The payload is on
``comms.connected``         ``bool``                    A link to an operator is up
``detector.contact``        ``marine.Contact``          The nearest vessel in sight, where the platform
                                                        has a detector. Another robot reads a scout's as
                                                        ``$peer.scout.detector.contact``
==========================  ==========================  ===============================================

A key fits a port of its own type only. The behaviors already read those they need, so most missions
name few.

Keys of your own
----------------

All keys together are the *blackboard*. With plugins, one node's output can be another's input. Declare
a key for it beside ``root``, with its type, as in ``blackboard: { found: int }``, and bind both ports to
``$found``. A key's name has at most 64 letters, digits, ``_``, ``-`` and ``.``, and does not start with
``peer.``. Of the nodes above only ``TagContact`` needs a key of your own.

When a key has no value
-----------------------

A key of the platform is good for one second, but ``platform.spec`` for good. When the platform has
never reported it, or not for longer than that:

- A port that needs a value **fails its node**. The Core prints ``input port 'position' has no value``, with
  the key. What then happens is up to the node's parent, as after any other failure.
- An optional port reads nothing, and the node flies on.

Next: :doc:`composites`.
