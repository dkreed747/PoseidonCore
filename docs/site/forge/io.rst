Platform I/O
============

An ``Io`` joins the Core to a vehicle: it pushes telemetry in and sends commands out.

.. doxygenclass:: poseidon::Io

.. doxygenclass:: poseidon::Ingest

.. doxygenclass:: poseidon::Commands

.. doxygentypedef:: poseidon::Settings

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

.. doxygenstruct:: poseidon::Key
