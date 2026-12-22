Testing a node
==============

``NodeTest`` runs one node in a GoogleTest test, without a Core or a mission: set its inputs, tick it,
read its outputs. Every example here is a test that CI runs.

.. literalinclude:: ../../../plugins/example/tests/node_test.cpp
   :language: cpp
   :start-after: // docs: first
   :end-before: // docs: end first

Set up
------

Node classes are private to the plugin's source file, so the test includes that file:

.. literalinclude:: ../../../plugins/example/tests/node_test.cpp
   :language: cpp
   :end-before: // docs: first

In the plugin's ``CMakeLists.txt``:

.. literalinclude:: ../../../plugins/example/CMakeLists.txt
   :language: cmake
   :start-after: # docs: test
   :end-before: # docs: end test

Once the plugin is built, as in :doc:`../first-plugin`, run the tests:

.. literalinclude:: ../../../plugins/example/fly.sh
   :language: sh
   :start-after: # docs: test
   :end-before: # docs: end test

A struct and an output
----------------------

A port takes your own type, and one you leave alone has its default.

.. literalinclude:: ../../../plugins/example/tests/node_test.cpp
   :language: cpp
   :start-after: // docs: struct
   :end-before: // docs: end struct

A node that breaks
------------------

A throw, such as a read of a key with no value, is a ``Failure`` with a fault, as in the Core. What
the Core refuses before it flies, such as a required port that nothing sets, throws from ``tick``.

.. literalinclude:: ../../../plugins/example/tests/node_test.cpp
   :language: cpp
   :start-after: // docs: missing
   :end-before: // docs: end missing

When a tick fails and you do not know why, print the faults:

.. code-block:: cpp

   EXPECT_EQ(node.tick(), Status::Success) << testing::PrintToString(node.faults());

A behavior that steers
----------------------

A port whose default is a key, such as ``nav.position``, has no value until the test gives it one. So
set the telemetry that the behavior needs, by port name. ``expire`` takes a value away, as when a
sensor goes quiet. ``get`` and ``wrote`` see the last tick only. ``LocalPosition2D`` is from
``marine/platform.hpp``, so this test links ``Poseidon::uuv``, as its plugin does.

.. literalinclude:: ../../../plugins/behaviors/tests/move_to_waypoint_test.cpp
   :language: cpp
   :start-after: // docs: behavior
   :end-before: // docs: end behavior

Time and children
-----------------

``tick(9)`` ticks 9 seconds after the last tick. A child is only the status that it returns. ``stop``
ends a run early, which is where a node that keeps a plain member forgets to reset it. This is the
standard plugin's ``Timeout``:

.. literalinclude:: ../../../plugins/standard/src/standard.cpp
   :language: cpp
   :start-at: // Fails once the child has been running
   :end-before: // Ticks the child only while

.. literalinclude:: ../../../plugins/standard/tests/timeout_test.cpp
   :language: cpp
   :start-after: // docs: decorator
   :end-before: // docs: end decorator

What it does not test
---------------------

A mission file, two nodes together, or a mission that resumes after a failure. For those, fly a
mission: see :doc:`../first-plugin`. An ``Io`` has a test of its own: see :doc:`../guide/io`.

Reference
---------

.. doxygenclass:: poseidon::NodeTest

.. doxygenfunction:: poseidon::PrintTo(Status, std::ostream*)

.. doxygenfunction:: poseidon::PrintTo(StopReason, std::ostream*)
