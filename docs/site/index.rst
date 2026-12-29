Poseidon
========

Poseidon carries out a robot's mission without a pilot. You write the mission in a file, as a *behavior
tree*: what to do, in which order, and what to do instead when something fails. The *Core* runs it, and
asks the tree ten times a second what the robot does now. New behaviors and vehicles are plugins in C++,
and your own programs start, follow and stop a mission over an API.

.. figure:: ../demo-track.png
   :width: 360
   :alt: The demo's track: a waypoint, a drift area, a survey leg with the payload on, and a circle

   The demo mission in the simulator, under water: drive to a point, drift there in a current, survey a
   leg with the payload on, then come up and circle.

See it fly
----------

.. include:: /clone.inc

Then make the demo's image, which is the Core's plus what draws a track, and fly the demo. It draws the picture
above, in ``demo/out/track.png``:

.. code-block:: sh

   export DEMO_UID=$(id -u)
   CORE=poseidon-core docker compose -f demo/compose.yaml build
   docker compose -f demo/compose.yaml up

It prints ``mission succeeded``. The mission is ``demo/mission.yaml``, with two subtrees from
``demo/trees/``. So far Poseidon has flown in simulators only.

Make it yours
-------------

================================  ===================================  =======================================================
Write                             To                                   In
================================  ===================================  =======================================================
:doc:`A mission <guide/mission>`  Say what the vehicle does            A YAML file
:doc:`A plugin <first-plugin>`    Add a behavior, or your own vehicle  C++
A client                          Start, follow and stop a mission     :doc:`Python <client/first>` or :doc:`C++ <client/cpp>`
================================  ===================================  =======================================================

To save, fly, change and stop a mission from the command line: :doc:`guide/operate`.

To look something up: the reference of :doc:`Forge <forge/nodes>` and of the :doc:`API <client/reference>`.

Before you build on it: :doc:`what stays the same <promises>` from version 1.0.0 on.

.. toctree::
   :hidden:
   :caption: Write a mission

   guide/mission
   guide/ports
   guide/composites
   guide/subtrees
   guide/fallback
   guide/refusals

.. toctree::
   :hidden:
   :caption: Fly a mission

   guide/operate

.. toctree::
   :hidden:
   :caption: Write a plugin

   first-plugin
   guide/behavior
   guide/values
   guide/progress
   guide/io
   guide/link
   guide/team
   guide/fly

.. toctree::
   :hidden:
   :caption: Write a client

   client/first
   client/cpp
   client/reference

.. toctree::
   :hidden:
   :caption: Forge reference

   forge/nodes
   forge/ports
   forge/types
   forge/io
   forge/link
   forge/team
   forge/plugin
   forge/testing
   forge/core

.. toctree::
   :hidden:
   :caption: Newer versions

   promises
