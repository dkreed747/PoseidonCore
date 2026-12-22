Your first plugin
=================

From an empty folder to a condition that the Core flies. Paste each block into the file it names. The
files are in ``plugins/example``, and CI follows this guide with them.

Before you start
----------------

You need Docker and a clone of the repository:

.. code-block:: sh

   git clone https://github.com/dkreed747/PoseidonCore
   cd PoseidonCore

From its root, build the Core's image, and the image that plugins are built in. The first time takes
10 to 15 minutes, as it builds and tests the whole Core:

.. literalinclude:: ../../plugins/example/fly.sh
   :language: sh
   :start-after: # docs: images
   :end-before: # docs: end images

Then make a folder for your plugin beside the clone, **not in it**. Every later command runs in it:

.. literalinclude:: ../../plugins/example/fly.sh
   :language: sh
   :start-after: # docs: folder
   :end-before: # docs: end folder

A condition
-----------

``src/example.cpp`` begins:

.. literalinclude:: ../../plugins/example/src/example.cpp
   :language: cpp
   :end-before: // docs: condition

A node's ports are members of its class. A tick reads one by calling it.

.. literalinclude:: ../../plugins/example/src/example.cpp
   :language: cpp
   :start-after: // docs: condition
   :end-before: // docs: end condition

See :cpp:class:`poseidon::Condition` and :cpp:class:`poseidon::In`.

A type of your own
------------------

A port carries any plain struct or enum, once one line gives it a name. An input can have a default,
and an output is written with ``set``.

.. literalinclude:: ../../plugins/example/src/example.cpp
   :language: cpp
   :start-after: // docs: struct
   :end-before: // docs: end struct

See :doc:`forge/types` and :cpp:class:`poseidon::Out`.

Register them
-------------

The name given here is the ``type:`` that a mission writes. This ends the file.

.. literalinclude:: ../../plugins/example/src/example.cpp
   :language: cpp
   :start-after: // docs: register
   :end-before: // docs: end register

Test them
---------

``tests/node_test.cpp`` ticks each node without a Core. :doc:`forge/testing` has more.

.. literalinclude:: ../../plugins/example/tests/node_test.cpp
   :language: cpp
   :end-before: // docs: first

.. literalinclude:: ../../plugins/example/tests/node_test.cpp
   :language: cpp
   :start-after: // docs: first
   :end-before: // docs: end first

.. literalinclude:: ../../plugins/example/tests/node_test.cpp
   :language: cpp
   :start-after: // docs: struct
   :end-before: // docs: end struct
   :append: }  // namespace

The build file
--------------

``CMakeLists.txt``. ``Poseidon::forge`` is the only library a plugin needs.

.. literalinclude:: ../../plugins/example/CMakeLists.txt
   :language: cmake
   :start-after: # docs: build
   :end-before: # docs: end build

.. literalinclude:: ../../plugins/example/CMakeLists.txt
   :language: cmake
   :start-after: # docs: test
   :end-before: # docs: end test

Build, and run the tests:

.. literalinclude:: ../../plugins/example/fly.sh
   :language: sh
   :start-after: # docs: build
   :end-before: # docs: end build

.. literalinclude:: ../../plugins/example/fly.sh
   :language: sh
   :start-after: # docs: test
   :end-before: # docs: end test

Fly it
------

``mission.yaml`` asks both conditions again every tick. When one fails, so does the mission.

.. literalinclude:: ../../plugins/example/mission.yaml
   :language: yaml

Put the plugin where the Core looks for plugins, and see that the Core lists its nodes:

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

Name it
-------

The Core refuses to start when two plugins register one name. So before you load a plugin of your own
beside this one, change:

- In ``CMakeLists.txt``, ``poseidon_example``: the project, the target and so the ``.so``.
- In the source, the node names in ``POSEIDON_PLUGIN`` and the type name ``example.Band``.

Or take ``libposeidon_example.so`` out of ``deploy/plugins/``.

Next: :doc:`guide/behavior`.
