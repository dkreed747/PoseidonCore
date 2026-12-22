Poseidon
========

A behavior-tree autonomy runtime for robots. The Core flies a mission: a tree of behaviors, checks
and platform commands, written in a file. You add your own as plugins, in C++, against one small
library called Forge. Your own programs start, follow and stop a mission over its API.

.. toctree::
   :maxdepth: 1
   :caption: Write a mission

   guide/mission
   guide/ports
   guide/composites
   guide/subtrees
   guide/fallback
   guide/refusals

.. toctree::
   :maxdepth: 1
   :caption: Write a plugin

   first-plugin
   guide/behavior
   guide/values
   guide/progress
   guide/io
   guide/fly

.. toctree::
   :maxdepth: 1
   :caption: Write a client

   client/first
   client/cpp
   client/reference

.. toctree::
   :maxdepth: 1
   :caption: Forge reference

   forge/nodes
   forge/ports
   forge/types
   forge/io
   forge/plugin
   forge/testing
   forge/core
