Poseidon
========

A behavior-tree autonomy runtime for robots. The Core flies a mission: a tree of behaviors, checks
and platform commands. You add your own as plugins, in C++, against one small library called Forge.

.. toctree::
   :caption: Write a plugin

   first-plugin
   guide/behavior
   guide/values
   guide/progress
   guide/io
   guide/fly

.. toctree::
   :caption: Forge reference

   forge/nodes
   forge/ports
   forge/types
   forge/io
   forge/plugin
   forge/testing
   forge/core
