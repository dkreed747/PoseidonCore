Ports
=====

A node reads and writes only through its ports, which are members of its class.

.. doxygenclass:: poseidon::In

.. doxygenclass:: poseidon::Out

How fresh a value is
--------------------

A plain read gives the value or nothing. ``sample`` also says how old it is and in which tick it was
written. This node acts on each fix once, and tells a sensor that went quiet from one that never
spoke:

.. literalinclude:: ../../../libs/core_engine/tests/freshness_test.cpp
   :language: cpp
   :start-after: // docs: sample
   :end-before: // docs: end sample

.. doxygenstruct:: poseidon::Sample

================================  =========  ==============  ==============  =========
The port is                       ``value``  ``age``         ``tick``        ``bound``
================================  =========  ==============  ==============  =========
Bound to a key with a value       The value  Since written   When written    Yes
Bound to a key that is too old    Null       Since written   When written    Yes
Bound to a key never written      Null       Infinity        0               Yes
A command, after its tree ended   Null       Infinity        0               Yes
A literal: a value, not a key     The value  0               1               Yes
Left unbound                      Null       Infinity        0               No
================================  =========  ==============  ==============  =========

A key can be written twice in one tick, by two nodes one after the other. A node that reads it between
them sees the same tick number again in the next tick, so it takes the second value for one it has seen.

How long a read lasts, and what is too large for a port: :doc:`../guide/values`.

Bindings and checks
-------------------

.. doxygenclass:: poseidon::NoValue

.. doxygenstruct:: poseidon::Ref

.. doxygentypedef:: poseidon::Check

What a node remembers
---------------------

.. doxygenclass:: poseidon::State

.. doxygenenum:: poseidon::Lasts
