Your first plugin
=================

``plugins/example`` is a whole plugin. Everything below is a part
of a file in it, and CI builds, tests and flies them all. The C++ parts, one after the other, are the
whole of ``src/example.cpp``, which begins:

.. literalinclude:: ../../plugins/example/src/example.cpp
   :language: cpp
   :end-before: // docs: condition

A condition
-----------

Its ports are members. A tick reads one by calling it.

.. literalinclude:: ../../plugins/example/src/example.cpp
   :language: cpp
   :start-after: // docs: condition
   :end-before: // docs: end condition

See :cpp:class:`poseidon::Condition` and :cpp:class:`poseidon::In`.

A type of your own
------------------

A port carries any plain struct or enum, once one line gives it a name. An input can have a default,
and an output is written with ``set``. A read lends the value until the tick ends, so take it as a
``const Band&``. To keep it for a later tick, copy it into a :cpp:class:`poseidon::State`.

.. literalinclude:: ../../plugins/example/src/example.cpp
   :language: cpp
   :start-after: // docs: struct
   :end-before: // docs: end struct

See :doc:`forge/types` and :cpp:class:`poseidon::Out`.

Register them
-------------

The name given here is the ``type:`` that a mission writes.

.. literalinclude:: ../../plugins/example/src/example.cpp
   :language: cpp
   :start-after: // docs: register
   :end-before: // docs: end register

The build file
--------------

``Poseidon::forge`` is the only library a plugin needs.

.. literalinclude:: ../../plugins/example/CMakeLists.txt
   :language: cmake
   :start-after: # docs: build
   :end-before: # docs: end build

A mission that uses it
----------------------

Both conditions are asked again every tick. When one fails, so does the mission.

.. literalinclude:: ../../plugins/example/mission.yaml
   :language: yaml

Build, load and fly it
----------------------

You need Docker and a clone of the repository. Run these from its root. First the Core's image, and
the image that plugins are built in:

.. literalinclude:: ../../plugins/example/fly.sh
   :language: sh
   :start-after: # docs: images
   :end-before: # docs: end images

Build the plugin:

.. literalinclude:: ../../plugins/example/fly.sh
   :language: sh
   :start-after: # docs: build
   :end-before: # docs: end build

Put it where the Core looks for plugins, and see that the Core lists its nodes:

.. literalinclude:: ../../plugins/example/fly.sh
   :language: sh
   :start-after: # docs: load
   :end-before: # docs: end load

Fly the mission in the built-in simulator, as fast as the machine can. It prints
``mission succeeded``:

.. literalinclude:: ../../plugins/example/fly.sh
   :language: sh
   :start-after: # docs: fly
   :end-before: # docs: end fly

Start your own
--------------

Copy the folder, then rename what names the example. The Core refuses to start when two plugins
register one name.

- In ``CMakeLists.txt``, ``poseidon_example``: the project, the target and so the ``.so``.
- In the source, the node names in ``POSEIDON_PLUGIN`` and the type name ``example.Band``.
- In ``tests/``, the node names, and the source file that ``node_test.cpp`` includes.
- In ``fly.sh`` and ``mission.yaml``, the paths and node types that you changed.

Or take ``libposeidon_example.so`` out of ``deploy/plugins/`` when you load a copy that keeps the
names.
