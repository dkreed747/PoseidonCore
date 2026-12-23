Platform I/O
============

An ``Io`` joins the Core to a vehicle: it pushes telemetry in and sends commands out.

.. doxygenclass:: poseidon::Io

.. doxygenclass:: poseidon::Ingest

.. doxygenclass:: poseidon::Commands

.. doxygentypedef:: poseidon::Settings

What is safe
------------

The Core says which commands somebody commands now. What the platform does with the others is for its
``Io`` to decide, in ``send``. This one stops:

.. literalinclude:: ../../../libs/core_engine/tests/engine_test.cpp
   :language: cpp
   :start-after: // docs: safe
   :end-before: // docs: end safe

Nobody commands a key that a flying tree has not written for its max age, nor one whose last writer was
stopped, such as by a branch that takes over, nor any key from the first
tick after a stop. ``get`` is null then, so an ``Io`` that uses it tests it first. Give each command a safe action of its own, and write down what it is:
to stop the vehicle, a behavior only stops writing.

Every sample
------------

A key holds one value, the latest: of two pushes between two ticks, the first is lost. When a node
needs them all, declare the key as a list and push once per tick what came in since the last. Push
an empty list when the ``Io`` is made, or a node that needs the key fails in the first tick:

.. literalinclude:: ../../../libs/core_engine/tests/freshness_test.cpp
   :language: cpp
   :start-after: // docs: batch
   :end-before: // docs: end batch

The Core calls ``send`` once after every tick, so a node that reads the key in every tick gets each
ping once.

The keys it declares
--------------------

.. doxygenfunction:: poseidon::telemetry

.. doxygenfunction:: poseidon::command

.. doxygenfunction:: poseidon::shared

.. doxygenstruct:: poseidon::Key

.. doxygenvariable:: poseidon::kPeer
